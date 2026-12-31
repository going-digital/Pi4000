/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_mmu.h"

#if defined(CM5_CPU_TRIAL) && defined(CM5_MMU_KERNEL)
extern void m060_window_revoke(unsigned slot);
#define REVOKE(i) m060_window_revoke(i)
#else
#define REVOKE(i) ((void)0)
#endif

enum { WP = M060_WP, USED = 8, MODIFIED = M060_MODIFIED, SUPER = M060_SUPER, GLOBAL = 1024 };

static uint32_t offset_mask(const struct m060_mmu *m) { return (m->tcr & 0x4000) ? 8191 : 4095; }

/* The caller must flush all entries on a change of page size. */
void m060_flush(struct m060_mmu *m, bool all, bool include_global, uint32_t va, bool supervisor)
{
#ifdef CM5_SHADOW_TRIAL
    m060_count(all ? M060_ALL_FLUSHES : M060_PAGE_FLUSHES);
#endif
    for (unsigned bank = 0; bank < 2; bank++) {
        for (unsigned i = 0; i < 64; i++) {
            struct m060_entry *e = &m->atc[bank][i];
            if (!include_global && (e->attrs & GLOBAL))
                continue;
            if (all || (e->supervisor == supervisor && e->logical == (va & ~offset_mask(m)))) {
                if (!bank && e->valid) REVOKE(i);
                e->valid = false;
            }
        }
    }
}

static enum m060_fault protect(uint32_t attrs, bool supervisor, bool write)
{
    if (!supervisor && (attrs & SUPER))
        return M060_SUPERVISOR;
    if (write && (attrs & WP))
        return M060_WRITE_PROTECT;
    return M060_OK;
}

enum m060_fault m060_translate(struct m060_mmu *m, uint32_t va, bool supervisor, bool instruction,
                               bool write, uint32_t *pa)
{
    m->transparent = false;
    for (unsigned i = 0; i < 2; i++) {
        uint32_t t = m->ttr[instruction][i];
        if (!(t & 0x8000))
            continue;
        if (!(t & 0x4000) && !!(t & 0x2000) != supervisor)
            continue;
        if ((va ^ t) & 0xff000000u & ~(t << 8))
            continue;
        m->transparent = true;
        if (write && (t & WP))
            return M060_WRITE_PROTECT;
        *pa = va;
        return M060_OK;
    }
    if (!(m->tcr & 0x8000)) {
        if (write && (m->tcr & 0x20))
            return M060_WRITE_PROTECT;
        *pa = va;
        return M060_OK;
    }

    unsigned shift = (m->tcr & 0x4000) ? 13 : 12;
    uint32_t mask = offset_mask(m);
    struct m060_entry *slot = 0;
    unsigned capacity = (m->tcr & (instruction ? 0x400 : 0x800)) ? 32 : 64;
    /* Probe the most recent slot for this page first, then search
     * the full bank on a collision. Flush need only clear valid bits. */
    uint8_t *hint = &m->hint[instruction][((va >> shift) ^ (supervisor ? 32 : 0)) & 63];
    unsigned start = *hint;
    for (unsigned i = 0; i < capacity; i++) {
        unsigned index = (start+i) & (capacity-1);
        struct m060_entry *e = &m->atc[instruction][index];
        if (!e->valid || e->logical != (va & ~mask) || e->supervisor != supervisor)
            continue;
        enum m060_fault fault = protect(e->attrs, supervisor, write);
        if (fault)
            return fault;
        if (write && !(e->attrs & MODIFIED)) {
            slot = e; /* Rewalk before the first write to update the descriptor. */
            break;
        }
        if (i) *hint = index;
        *pa = e->physical | (va & mask);
        return M060_OK;
    }

    uint32_t addr = (m->root[supervisor] & ~511u) | ((va >> 25) * 4);
    uint32_t d, inherited = 0;
    for (unsigned level = 0; level < 2; level++) {
        if (!m->read32(m->bus, addr, &d))
            return M060_BUS;
        if (!(d & 2))
            return level ? M060_POINTER : M060_ROOT;
        inherited |= d & WP;
        if (!(d & USED) && !m->write32(m->bus, addr, d | USED))
            return M060_BUS;
        if (!level)
            addr = (d & ~511u) | (((va >> 18) & 127) * 4);
        else {
            unsigned entries = 1u << (18 - shift);
            addr = (d & ~(4 * entries - 1)) | (((va >> shift) & (entries - 1)) * 4);
        }
    }
    if (!m->read32(m->bus, addr, &d))
        return M060_BUS;
    if ((d & 3) == 2) {
        addr = d & ~3u;
        if (!m->read32(m->bus, addr, &d))
            return M060_BUS;
    }
    if ((d & 3) == 2) return M060_INDIRECT;
    if (!(d & 1))
        return M060_PAGE;
    enum m060_fault fault = protect(d | inherited, supervisor, write);
    uint32_t updated = d | USED | ((write && !fault) ? MODIFIED : 0);
    if (updated != d && !m->write32(m->bus, addr, updated))
        return M060_BUS;
    if (fault)
        return fault;
#ifdef CM5_SHADOW_TRIAL
    if (slot) m060_count(M060_D_UPGRADES);
    else if (!(m->tcr & (instruction ? 0x1000 : 0x2000)))
        m060_count(instruction ? M060_I_FILLS : M060_D_FILLS);
#endif
    if (!slot && !(m->tcr & (instruction ? 0x1000 : 0x2000)))
        slot = &m->atc[instruction][m->next[instruction]++ % capacity];
    if (slot && !instruction && slot->valid) REVOKE(slot-m->atc[0]);
    if (slot) *hint = slot - m->atc[instruction];
    if (slot)
        *slot = (struct m060_entry){va & ~mask, d & ~mask, updated | inherited, true, supervisor};
    *pa = (d & ~mask) | (va & mask);
    return M060_OK;
}

/* Restartable byte stream for the software bus. A fault leaves the failing
 * page untouched (descriptor updates are independent). Never replay an
 * earlier write or a device read when retrying the remainder. */
struct m060_result m060_access_bytes(struct m060_mmu *m, uint32_t logical, bool supervisor,
                                     enum m060_access access, uint8_t *bytes, uint32_t size)
{
    struct m060_result r = {M060_OK, 0, logical};
    bool write = access == M060_WRITE;
    while (r.completed < size) {
        uint32_t physical;
        r.fault = m060_translate(m, r.next, supervisor, access == M060_FETCH, write, &physical);
        if (r.fault)
            break;
        uint32_t count = (r.next | offset_mask(m)) - r.next + 1;
        if (count > size - r.completed)
            count = size - r.completed;
        if (!m->transfer || !m->transfer(m->bus, physical, bytes + r.completed, count, write)) {
            r.fault = M060_BUS;
            break;
        }
        if (write && m->invalidate)
            m->invalidate(m->bus, physical, count);
        r.completed += count;
        r.next += count;
    }
    return r;
}
