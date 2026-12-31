/* SPDX-License-Identifier: MPL-2.0
 * MC68060UM section 4. Shared guest translation model.
 * Callbacks deal in guest physical addresses and decoded 32-bit words.
 * Never cast a guest descriptor address to a native pointer. */
#ifndef EMU68_M060_MMU_H
#define EMU68_M060_MMU_H
#include <stdbool.h>
#include <stdint.h>

#ifdef CM5_SHADOW_TRIAL
/* Single CPU writer, sampled by the lab network core. */
enum m060_metric { M060_FETCHES, M060_DATA_READS, M060_DATA_WRITES, M060_I_FILLS, M060_D_FILLS,
                   M060_D_UPGRADES, M060_ALL_FLUSHES, M060_PAGE_FLUSHES, M060_METRICS };
extern uint32_t m060_metrics[M060_METRICS];
static inline void m060_count(enum m060_metric metric)
{
    uint32_t *p=&m060_metrics[metric];
    __atomic_store_n(p,__atomic_load_n(p,__ATOMIC_RELAXED)+1,__ATOMIC_RELAXED);
}
#endif

enum m060_fault {
    M060_OK,
    M060_BUS,
    M060_ROOT,
    M060_POINTER,
    M060_PAGE,
    M060_SUPERVISOR,
    M060_INDIRECT,
    M060_WRITE_PROTECT
};
struct m060_entry {
    uint32_t logical, physical, attrs;
    bool valid, supervisor;
};
struct m060_mmu {
    uint32_t root[2];   /* user, supervisor */
    uint32_t ttr[2][2]; /* data, instruction */
    uint16_t tcr;
    bool transparent;
    struct m060_entry atc[2][64];
    uint32_t next[2];
    uint8_t hint[2][64]; /* Index only. Always validate tag, FC and rights. */
    void *bus;
    /* Page-local raw guest bytes. Each callback succeeds in full or fails
     * before transferring any bytes. Invalidate translated code on writes. */
    bool (*transfer)(void *, uint32_t, uint8_t *, uint32_t, bool write);
    void (*invalidate)(void *, uint32_t, uint32_t);
    bool (*read32)(void *, uint32_t, uint32_t *);
    bool (*write32)(void *, uint32_t, uint32_t);
};
/* A hint is only a slot number. Use the live ATC entry, including
 * permissions and modified state, on every lookup. Anything requiring a
 * walk, transparent translation or fault goes to m060_translate. */
enum { M060_WP=4, M060_MODIFIED=16, M060_SUPER=128 };
static inline bool m060_atc_hit(struct m060_mmu *m, uint32_t va, bool super,
                                bool ins, bool write, uint32_t *pa)
{
    if (!(m->tcr & 0x8000) || ((m->ttr[ins][0]|m->ttr[ins][1]) & 0x8000))
        return false;
    unsigned shift=(m->tcr & 0x4000) ? 13 : 12;
    uint32_t mask=(1u<<shift)-1;
    unsigned i=m->hint[ins][((va>>shift) ^ (super ? 32 : 0)) & 63];
    if (i >= ((m->tcr & (ins ? 0x400 : 0x800)) ? 32u : 64u)) return false;
    const struct m060_entry *entry=&m->atc[ins][i];
    if (!entry->valid || entry->logical!=(va & ~mask) || entry->supervisor!=super ||
        (!super && (entry->attrs & M060_SUPER)) ||
        (write && (entry->attrs & (M060_WP|M060_MODIFIED))!=M060_MODIFIED))
        return false;
    m->transparent=false;
    *pa=entry->physical | (va & mask);
    return true;
}

enum m060_fault m060_translate(struct m060_mmu *, uint32_t logical, bool supervisor,
                               bool instruction, bool write, uint32_t *physical);
void m060_flush(struct m060_mmu *, bool all, bool include_global, uint32_t logical,
                bool supervisor);
enum m060_access { M060_READ, M060_WRITE, M060_FETCH };
struct m060_result {
    enum m060_fault fault;
    uint32_t completed, next;
};
struct m060_result m060_access_bytes(struct m060_mmu *, uint32_t logical, bool supervisor,
                                     enum m060_access, uint8_t *, uint32_t size);
#endif
