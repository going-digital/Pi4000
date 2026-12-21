/* SPDX-License-Identifier: MPL-2.0
 * Single-instruction translation mode. No translated-mode entry is ever
 * installed in the identity JIT's PC hash, return stack or LRU. */
#include "support.h"
#include "tlsf.h"
#include "cache.h"
#include "m060_arm.h"

extern int SYSReadValFromAddr(uint64_t *, uint64_t *, int, uint64_t);
extern int SYSWriteValToAddr(uint64_t, uint64_t, int, uint64_t);
extern void LRU_InvalidateAll(void);
extern uint32_t EPOCH;
extern unsigned m060_compile(uint32_t, uint32_t *, unsigned);

/* Probe only guest RAM/ROM mappings. In particular never treat the Pi's
 * peripheral window or JIT aliases as page-table memory. */
static bool mapped(uint32_t addr, bool write)
{
    if (addr < 0x200000 || addr >= 0xf0000000) return false;
    uintptr_t saved, par;
    __asm__ volatile("mrs %0, par_el1" : "=r"(saved));
    if (addr >= 0x01000000 && addr < 0x30000000) {
        if (write) __asm__ volatile("at s1e1w, %0" :: "r"((uintptr_t)addr));
        else __asm__ volatile("at s1e1r, %0" :: "r"((uintptr_t)addr));
    } else {
        if (write) __asm__ volatile("at s1e0w, %0" :: "r"((uintptr_t)addr));
        else __asm__ volatile("at s1e0r, %0" :: "r"((uintptr_t)addr));
    }
    __asm__ volatile("isb; mrs %0, par_el1; msr par_el1, %1" : "=&r"(par) : "r"(saved) : "memory");
    return !(par & 1);
}

static bool physical(void *bus, uint32_t pa, uint8_t *p, uint32_t n, bool write)
{
    (void)bus;
    /* The ARM map is 4 KiB even for an 8 KiB guest page. */
    if (mapped(pa, write)) {
        if ((pa & 4095) + n > 4096 && !mapped(pa+n-1, write)) return false;
        if (write) __builtin_memcpy((void *)(uintptr_t)pa, p, n);
        else __builtin_memcpy(p, (void *)(uintptr_t)pa, n);
        return true;
    }
    if (pa >= 0x1000000) return false;
    /* Preserve operand widths on the chipset bus. */
    while (n) {
        unsigned size = n >= 4 ? 4 : n >= 2 ? 2 : 1;
        uint64_t v = 0, high = 0;
        if (write) {
            for (unsigned i = 0; i < size; ++i) v = v << 8 | p[i];
            if (!SYSWriteValToAddr(v, 0, size, pa)) return false;
        } else {
            if (!SYSReadValFromAddr(&v, &high, size, pa)) return false;
            for (unsigned i = 0; i < size; ++i) p[i] = v >> (8*(size-1-i));
        }
        p += size;
        pa += size;
        n -= size;
    }
    return true;
}
static bool descriptor(void *bus, uint32_t pa, uint32_t *value)
{
    if (pa >= 0xa00000 && pa < 0x1000000) return false;
    return physical(bus, pa, (uint8_t *)value, 4, false);
}
static bool update(void *bus, uint32_t pa, uint32_t value)
{
    if (pa >= 0xa00000 && pa < 0x1000000) return false;
    return physical(bus, pa, (uint8_t *)&value, 4, true);
}
struct m060_exec m060_live = {.mmu = {.transfer = physical, .read32 = descriptor, .write32 = update}};
bool m060_compiling, m060_running;
enum { SLOTS = 64, CODE_WORDS = 4096 };
static struct slot {
    uint32_t *code, pc;
    unsigned bytes;
    uint8_t image[M060_WINDOW];
} slots[SLOTS];


void m060_reset(void)
{
    m060_flush(&m060_live.mmu, true, true, 0, false);
    for (unsigned i = 0; i < SLOTS; ++i) slots[i].bytes = 0;
    m060_live.halted = m060_running = m060_compiling = false;
}

uint64_t m060_code(uint32_t addr, unsigned n)
{
    return m060_window(&m060_live, addr, n);
}

static void finish(void)
{
    struct m060_exec *e = &m060_live;
    m060_running = false;
    if (!m060_finish(e)) {
        kprintf("[060] Double fault or unsupported bus cycle PC=%08x VA=%08x FSLW=%08x\n",
                e->pc, e->fault_address, e->fslw);
        return;
    }
    if (!m060_enabled(e->cpu)) {
        m060_reset();
        cache_invalidate_all(ICACHE);
        LRU_InvalidateAll();
        ++EPOCH;
    }
}

void m060_done(void) { finish(); }

void m060_irq(struct M68KState *cpu, unsigned level)
{
    struct m060_exec *e = &m060_live;
    if (e->halted) return;
    m060_begin(e, cpu);
    if (m060_frame(e, 0x60 + level*4, 0, 0))
        cpu->SR = (cpu->SR & ~SR_IPL) | ((level & 7) << 8);
}

void (*m060_prepare(struct M68KState *cpu))(void)
{
    struct m060_exec *e = &m060_live;
    if (e->halted) return 0;
    m060_begin(e, cpu);
    if (cpu->PC & 1) {
        e->exception = 0x200c;
        e->first = cpu->PC;
        finish();
        return 0;
    }
    unsigned bytes;
    m060_compiling = true;
    if (!m060_fetch(e, &bytes, M68K_GetINSNLength) || m060_control(e, e->op)) {
        m060_compiling = false;
        finish();
        return 0;
    }
    /* MOVES uses the alternate function code for its data operand. */
    if ((e->op & 0xff00) == 0x0e00 && (e->op & 0xc0) != 0xc0)
        e->function = ((e->image[2] & 8) ? cpu->DFC : cpu->SFC) & 7;

    struct slot *s = &slots[(cpu->PC >> 1) % SLOTS];
    if (!s->code) s->code = tlsf_malloc_aligned(jit_tlsf, CODE_WORDS*4, 64);
    uintptr_t entry = (uintptr_t)s->code | 0x1000000000ULL;
    /* Compare the actual bytes after every translation and permission
     * check. This also catches DMA, physical aliases and root switches. */
    if (s->pc != cpu->PC || s->bytes != bytes || __builtin_memcmp(e->image, s->image, bytes)) {
        unsigned n = s->code ? m060_compile(cpu->PC, s->code, CODE_WORDS) : 0;
        if (!n) {
            s->bytes = 0;
            m060_compiling = false;
            e->halted = true;
            finish();
            return 0;
        }
        arm_flush_dcache_for_jit((uintptr_t)s->code, n*4);
        arm_flush_icache_for_jit(entry, n*4);
        __builtin_memcpy(s->image, e->image, bytes);
        s->pc = cpu->PC;
        s->bytes = bytes;
    }
    m060_compiling = false;
    m060_running = true;
    return (void (*)(void))entry;
}
