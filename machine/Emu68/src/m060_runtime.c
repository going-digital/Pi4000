/* SPDX-License-Identifier: MPL-2.0
 * MC68060UM sections 4 and 8.4.4. Guest bus data is always big endian. */
#include "m060_runtime.h"

void m060_begin(struct m060_exec *e, struct M68KState *c)
{
    struct m060_mmu *m = &e->mmu;
    if (m->root[0] != c->URP || m->root[1] != c->SRP || m->tcr != c->TCR ||
        m->ttr[0][0] != c->DTT0 || m->ttr[0][1] != c->DTT1 ||
        m->ttr[1][0] != c->ITT0 || m->ttr[1][1] != c->ITT1) {
        m060_flush(m, true, true, 0, false);
        m->root[0] = c->URP;
        m->root[1] = c->SRP;
        m->tcr = c->TCR;
        m->ttr[0][0] = c->DTT0;
        m->ttr[0][1] = c->DTT1;
        m->ttr[1][0] = c->ITT0;
        m->ttr[1][1] = c->ITT1;
    }
    e->cpu = c;
    e->pc = c->PC;
    e->fetched = 0;
    e->fslw = e->exception = e->op = 0;
    e->supervisor = (c->SR & SR_S) != 0;
    e->function = e->supervisor ? 5 : 1;
    __builtin_memcpy(e->before, c, sizeof(e->before));
}

static bool fault(struct m060_exec *e, enum m060_fault why, uint32_t va,
                  unsigned size, enum m060_access access, bool later, bool table)
{
    static const uint16_t cause[] = {
        [M060_ROOT] = 0x1000, [M060_POINTER] = 0x800, [M060_INDIRECT] = 0x400,
        [M060_PAGE] = 0x200, [M060_SUPERVISOR] = 0x100, [M060_WRITE_PROTECT] = 0x80
    };
    bool fetch = access == M060_FETCH, write = access == M060_WRITE;
    unsigned fc = fetch ? (e->supervisor ? 6 : 2) : e->function;
    unsigned sz = size == 1 ? 0 : size == 2 ? 1 : size == 4 ? 2 : 3;
    uint32_t status = (fc << 16) | (sz << 21) | (write ? 0x800000 : 0x1000000);
    if (fetch) status |= 0x8000;
    if (later || (fetch && va != e->pc)) status |= 0x8000000;
    if (e->mmu.transparent) status |= 8;
    if (e->cpu->BUSCR & 0x80000000u) status |= 0x2000000;
    if (!fetch && ((e->op & 0xffc0) == 0x4ac0 ||
        ((e->op & 0xf9c0) == 0x08c0 && (e->op & 0x600)))) status |= 0x3800000;
    e->fslw = status | (why == M060_BUS ? (table ? 0x40 : write ? 16 : 32) : cause[why]);
    e->fault_address = fetch ? e->pc : va;
    return false;
}

/* Resolve both pages before issuing a split write. A cross-page permission
 * failure must not touch the first page or a memory-mapped device. */
bool m060_operand(struct m060_exec *e, uint32_t va, uint8_t *data, unsigned size,
                  enum m060_access access)
{
    if (e->fslw || e->halted || !size || size > 16) return false;
    struct m060_mmu *m = &e->mmu;
    bool write = access == M060_WRITE;
    bool super = access == M060_FETCH ? e->supervisor : !!(e->function & 4);
    uint32_t mask = (m->tcr & 0x4000) ? 8191 : 4095;
    unsigned first = (va | mask) - va + 1;
    if (first > size) first = size;
    uint32_t pa[2];
    unsigned pages = first < size ? 2 : 1;
    for (unsigned i = 0; i < pages; ++i) {
        enum m060_fault why = m060_translate(m, va + i*first, super, access == M060_FETCH,
                                             write, pa+i);
        if (why) return fault(e, why, va, size, access, i != 0, true);
    }
    for (unsigned i = 0; i < pages; ++i) {
        unsigned n = i ? size-first : first;
        if (!m->transfer(m->bus, pa[i], data + i*first, n, write))
            return fault(e, M060_BUS, va, size, access, i != 0, false);
        if (write && m->invalidate) m->invalidate(m->bus, pa[i], n);
    }
    return true;
}

static void put32(uint8_t *p, uint32_t n)
{
    p[0] = n >> 24; p[1] = n >> 16; p[2] = n >> 8; p[3] = n;
}

/* The saved context stores architectural SR (C/V already normalized). */
bool m060_frame(struct m060_exec *e, unsigned type, uint32_t first, uint32_t second)
{
    struct M68KState *c = e->cpu;
    unsigned fmt = type >> 12;
    unsigned length = fmt == 4 ? 16 : fmt == 2 || fmt == 3 ? 12 : 8;
    uint8_t frame[16], dest[4];
    /* A7 is authoritative in supervisor mode, including SR.M. */
    uint32_t sp = ((c->SR & SR_S) ? c->A[7].u32 : c->ISP.u32) - length;
    frame[0] = c->SR >> 8; frame[1] = c->SR;
    put32(frame+2, c->PC);
    frame[6] = type >> 8; frame[7] = type;
    put32(frame+8, fmt == 4 ? second : first);
    put32(frame+12, first);
    /* A second fault while stacking or reading the vector must never
     * recurse on the same unmapped stack. */
    if (m060_access_bytes(&e->mmu, sp, true, M060_WRITE, frame, length).fault ||
        m060_access_bytes(&e->mmu, c->VBR + (type & 4095), true, M060_READ, dest, 4).fault) {
        e->halted = true;
        return false;
    }
    c->A[7].u32 = c->ISP.u32 = c->MSP.u32 = sp;
    c->PC = (uint32_t)dest[0]<<24 | (uint32_t)dest[1]<<16 | dest[2]<<8 | dest[3];
    c->SR = (c->SR & 0x171f) | SR_S;
    c->BUSCR = m060_shadow_locks(c->BUSCR);
    return true;
}

bool m060_finish(struct m060_exec *e)
{
    if (e->halted) return false;
    if (e->fslw) {
        __builtin_memcpy(e->cpu, e->before, sizeof(e->before));
        return m060_frame(e, 0x4008, e->fslw, e->fault_address);
    }
    if (e->exception) return m060_frame(e, e->exception, e->first, e->second);
    return true;
}

bool m060_control(struct m060_exec *e, uint16_t op)
{
    struct M68KState *c = e->cpu;
    bool plpa = m060_plpa(op);
    if (!plpa && (op & 0xffe0) != 0xf500) return false;
    if (!e->supervisor) {
        e->exception = 8*4;
        return true;
    }
    unsigned reg = op & 7;
    uint32_t va = c->A[reg].u32;
    e->function = c->DFC & 7;
    bool super = (e->function & 4) != 0;
    if (plpa) {
        bool write = !(op & 0x40);
        uint32_t pa;
        enum m060_fault why = m060_translate(&e->mmu, va, super, false, write, &pa);
        if (why) {
            fault(e, why, va, 4, write ? M060_WRITE : M060_READ, false, true);
            return true;
        }
        c->A[reg].u32 = pa;
        if (reg == 7) c->ISP.u32 = c->MSP.u32 = pa;
    } else {
        m060_flush(&e->mmu, op & 16, op & 8, va, super);
    }
    c->PC += 2;
    return true;
}

/* Length decoding can look ahead even for a one-word instruction. Never
 * issue a speculative fetch across an unmapped page for that lookahead. */
uint64_t m060_window(const struct m060_exec *e, uint32_t addr, unsigned n)
{
    uint32_t off = addr - e->pc;
    uint64_t value = 0;
    if (n <= 8 && off <= M060_WINDOW-n)
        for (unsigned i = 0; i < n; ++i) value = (value << 8) | e->image[off+i];
    return value;
}

bool m060_fetch(struct m060_exec *e, unsigned *length, int (*decode)(uint16_t *))
{
    __builtin_memset(e->image, 0, M060_WINDOW);
    unsigned have = 0, need = 2;
    while (have < need) {
        if (need > M060_WINDOW) { e->exception = 16; return false; }
        if (!m060_operand(e, e->pc + have, e->image + have, 2, M060_FETCH)) return false;
        have += 2;
        e->op = m060_window(e, e->pc, 2);
        need = 2*decode((uint16_t *)(uintptr_t)e->pc);
        if ((e->op & 0xffe0) == 0xf500 || m060_plpa(e->op)) need = 2;
    }
    *length = e->fetched = have;
    return true;
}
