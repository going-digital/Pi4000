/* SPDX-License-Identifier: MPL-2.0
 * Bounded MMU translation mode. No translated-mode entry is ever
 * installed in the identity JIT's PC hash, return stack or LRU. */
#include "support.h"
#include "tlsf.h"
#include "cache.h"
#include "m060_arm.h"
#include "cm5_perf.h"

extern int SYSReadValFromAddr(uint64_t *, uint64_t *, int, uint64_t);
extern int SYSWriteValToAddr(uint64_t, uint64_t, int, uint64_t);
extern void LRU_InvalidateAll(void);
extern uint32_t EPOCH;
extern unsigned m060_compile(uint32_t, uint32_t *, unsigned, bool *);

#include "m060_ram.h"
#include "m060_block.h"
#include "jit_limits.h"

/* Probe only guest RAM/ROM mappings. In particular never treat the Pi's
 * peripheral window or JIT aliases as page-table memory. */
static bool probe_page(uint32_t addr, bool write)
{
    uintptr_t saved, par;
    __asm__ volatile("mrs %0, par_el1" : "=r"(saved));
    if (m060_system_ram(sys_memory, addr)) {
        if (write) __asm__ volatile("at s1e1w, %0" :: "r"((uintptr_t)addr));
        else __asm__ volatile("at s1e1r, %0" :: "r"((uintptr_t)addr));
    } else {
        if (write) __asm__ volatile("at s1e0w, %0" :: "r"((uintptr_t)addr));
        else __asm__ volatile("at s1e0r, %0" :: "r"((uintptr_t)addr));
    }
    __asm__ volatile("isb; mrs %0, par_el1; msr par_el1, %1" : "=&r"(par) : "r"(saved) : "memory");
    return !(par & 1);
}

/* Cache only successful ARM probes, never guest translations. Read and
 * write permissions are independent. Every access still goes through the
 * guest ATC, including descriptor updates, and reads the current bytes. */
extern uint64_t m060_map_generation;
struct m060_probes m060_probes_live;
struct m060_slot *m060_hot[4096];
uint32_t m060_cold[4096];
static bool mapped(uint32_t addr, bool write)
{
    if (addr < 0x200000 || addr >= 0xf0000000) return false;
    uint64_t generation = __atomic_load_n(&m060_map_generation, __ATOMIC_ACQUIRE);
    return m060_probe_cached(&m060_probes_live, generation, addr, write, probe_page);
}

static bool physical(void *bus, uint32_t pa, uint8_t *p, uint32_t n, bool write)
{
    (void)bus;
    /* The ARM map is 4 KiB even for an 8 KiB guest page. */
    if (mapped(pa, write)) {
        if ((pa & 4095) + n > 4096 && !mapped(pa+n-1, write)) return false;
        uint8_t *ram = (uint8_t *)(uintptr_t)pa;
        uint8_t *dest = write ? ram : p;
        const uint8_t *from = write ? p : ram;
        switch (n) {
        case 1: *dest = *from; break;
        case 2: __builtin_memcpy(dest, from, 2); break;
        case 4: __builtin_memcpy(dest, from, 4); break;
        default: __builtin_memcpy(dest, from, n); break;
        }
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
/* Atomic compare-and-exchange for aligned TAS/CAS on memory shared
 * with other cores. Never use ARM exclusives on the peripheral window. */
static int compare_ram(uint32_t pa, unsigned size, const uint8_t *old, const uint8_t *data)
{
    extern uint8_t * volatile aga_code_chip;
    extern volatile uint32_t aga_code_chip_size;
    if ((pa & (size-1)) || size > 4) return -1;
    uint8_t *ram = (void *)(uintptr_t)pa;
    if (pa < 0x200000) {
        ram = __atomic_load_n(&aga_code_chip, __ATOMIC_ACQUIRE);
        if (!ram || pa + size > aga_code_chip_size) return -1;
        ram += pa;
    } else if (pa < 0x1000000 || !mapped(pa, true)) return -1;
#define TRY_WIDTH(T) do { \
    T expected, value; \
    __builtin_memcpy(&expected, old, sizeof(T)); \
    __builtin_memcpy(&value, data, sizeof(T)); \
    return __atomic_compare_exchange_n((T *)ram, &expected, value, false, \
                                        __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); \
} while (0)
    if (size == 1) TRY_WIDTH(uint8_t);
    if (size == 2) TRY_WIDTH(uint16_t);
    TRY_WIDTH(uint32_t);
#undef TRY_WIDTH
}

struct m060_exec m060_live = {.compare_exchange = compare_ram, .mmu = {.transfer = physical, .read32 = descriptor, .write32 = update}};
bool m060_compiling, m060_running;
enum { WAYS = 4, SETS = 4096, SLOTS = WAYS * SETS, CODE_WORDS = JIT_STAGE_WORDS };
_Static_assert((unsigned)CODE_WORDS > JIT_TAIL_WORDS, "reserve space for multi-instruction emission");
_Static_assert(2 * M060_MAX_BLOCK <= M060_WINDOW && M060_MAX_BLOCK <= 8,
               "block image must fit the window and at most two cache lines");
static uint32_t *arena;
static unsigned used, capacity;
static uint8_t victim[SETS];
static struct m060_slot slots[SLOTS];

static struct m060_slot *lookup(uint32_t pc)
{
    unsigned set = ((pc >> 1) ^ (pc >> 13)) % SETS;
    struct m060_slot *base = slots + set * WAYS, *empty = NULL;
    for (unsigned i = 0; i < WAYS; ++i) {
        if (!base[i].bytes) empty = &base[i];
        else if (base[i].pc == pc) return &base[i];
    }
    return empty ? empty : &base[victim[set]++ % WAYS];
}

static void discard_code(void)
{
    for (unsigned i = 0; i < SLOTS; ++i) slots[i].bytes = 0;
    used = 0;
}

void m060_reset(void)
{
    m060_flush(&m060_live.mmu, true, true, 0, false);
    discard_code();
    m060_live.depth = 0;
    m060_live.inhibit_irq = false;
    m060_live.halted = m060_running = m060_compiling = false;
}

uint64_t m060_code(uint32_t addr, unsigned n)
{
    return m060_window(&m060_live, addr, n);
}

#ifdef CM5_CPU_TRIAL
/* Single writer on the guest core. The network core samples modulo 2^32.
 * 1 singles, 2 original blocks, 3 WP141, 4 WP142, 5 WP143, 6 persistent, 7 extended MOVE. Never bypass the MMU. */
uint32_t m060_lab_mode=8;
static uint32_t lab_counts[7];
#define SAMPLE(i,n) __atomic_store_n(lab_counts+i, __atomic_load_n(lab_counts+i,__ATOMIC_RELAXED)+(n), __ATOMIC_RELAXED)
void m060_lab_stats(uint32_t mode, uint32_t *out)
{
    if (mode) __atomic_store_n(&m060_lab_mode,mode,__ATOMIC_RELEASE);
    out[0]=__atomic_load_n(&m060_lab_mode,__ATOMIC_ACQUIRE);
    for (unsigned i=0;i<7;i++) out[i+1]=__atomic_load_n(lab_counts+i,__ATOMIC_RELAXED);
}
#else
#define SAMPLE(i,n) ((void)0)
#endif
static bool was_mapped;
static void finish(void)
{
    struct m060_exec *e = &m060_live;
    if (e->fslw) SAMPLE(4,1);
    if (e->exception) SAMPLE(5,1);
    if (m060_running && (e->block_words>1 || e->tail_branch) && e->cpu->PC!=e->pc+2*e->block_words)
        SAMPLE(6,1);
    m060_running = false;
    if (!m060_finish(e)) {
        kprintf("[060] Double fault or unsupported bus cycle PC=%08x VA=%08x FSLW=%08x\n",
                e->pc, e->fault_address, e->fslw);
        return;
    }
    /* Guest data is already committed to the RAM/chipset bus. There
     * are no emulated dirty data lines to discard. Order these accesses
     * without issuing ARM DC operations against guest physical addresses. */
    if (e->cache.actions & (M060_DC_PUSH|M060_DC_INVALIDATE))
        __asm__ volatile("dsb sy" ::: "memory");
    if (e->cache.actions & M060_IC_INVALIDATE) {
        m060_evict(&e->cache,slots,SLOTS);
        /* The identity JIT can span arbitrary pages and aliases. Force
         * revalidation there, even for a targeted guest operation. */
        cache_invalidate_all(ICACHE);
        LRU_InvalidateAll();
        ++EPOCH;
    }
    if (was_mapped && !m060_enabled(e->cpu)) {
        bool inhibit = e->inhibit_irq;
        m060_reset();
        e->inhibit_irq = inhibit;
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
    m060_interrupt(e, level);
}

static bool publish(struct m060_slot *s, uint32_t pc)
{
    /* Reserve worst-case emission space, then keep only the occupied
     * cache lines. Code is never relocated. This path runs between
     * instructions, with no chained exits into the translated arena. */
    if (!arena) {
        for (capacity = 1024*1024; capacity >= CODE_WORDS; capacity /= 2) {
            arena = tlsf_malloc_aligned(jit_tlsf, capacity * sizeof(*arena), 64);
            if (arena) break;
        }
        if (!arena) return false;
    }
    if (capacity - used < CODE_WORDS) discard_code();
    s->code = arena + used;
    SAMPLE(3,1);
    PERF_START(begin);
    unsigned n = m060_compile(pc, s->code, CODE_WORDS, &s->resident);
    s->resident &= m060_plain(m060_live.op, false);
    if (!n || n > CODE_WORDS) return false;
    used += (n + 15u) & ~15u;
    arm_flush_dcache_for_jit((uintptr_t)s->code, n*4);
    arm_flush_icache_for_jit((uintptr_t)s->code | 0x1000000000ULL, n*4);
    PERF_ADD(translate_ticks, perf_ticks() - begin);
    PERF_ADD(translate, 1);
    return true;
}

/* Only normal RAM can be read ahead. The checked first fetch covers
 * the ARM read mapping of this entire 4 KiB page. */
const uint8_t *m060_block_ram(uint32_t pa, unsigned bytes)
{
    if (!m060_system_ram(sys_memory, pa) ||
        !m060_system_ram(sys_memory, pa + bytes - 1)) return NULL;
    return (const uint8_t *)(uintptr_t)pa;
}

#if defined(CM5_060_HYBRID) && defined(CM5_STRICT_FP)
#include "m060_precision.h"
/* Identity-mapped Fast RAM only. Re-read current code, never rely on a
 * previous translation or probe an adjacent page to extend a run. */
bool m060_try_fp(struct M68KState *cpu)
{
    extern int DisableFPU;
    uint32_t pc=cpu->PC;
    unsigned bytes=4096-(pc&4095);
    if (bytes>32) bytes=32;
    if (DisableFPU || m060_live.halted || m060_live.depth || (pc&1) ||
        m060_enabled(cpu) || ((cpu->ITT0|cpu->ITT1|cpu->DTT0|cpu->DTT1)&0x8000) ||
        !m060_block_ram(pc,bytes) || !mapped(pc,false)) return false;
    const uint8_t *code=(const uint8_t *)(uintptr_t)pc;
#ifdef CM5_LIVE_PROFILE
    extern void live_software(uint32_t, uint32_t, unsigned);
#endif
    unsigned n=m060_fp_run(cpu,code,bytes);
#ifdef CM5_ORBIT_PROFILE
    /* The first opcode has already passed the identity RAM and page
     * checks. Count successful runs, not speculative decoder probes. */
    if (n) {
        extern volatile uint32_t orbit_runs, orbit_ops, orbit_mul_long;
        extern volatile uint32_t orbit_imm, orbit_reg, orbit_cmp;
        unsigned word=(code[0]<<8)|code[1], ext=(code[2]<<8)|code[3];
        ++orbit_runs;
        orbit_ops+=n;
        if ((ext&127)==0x38) ++orbit_cmp;
        else if (word==0xf23c) ++orbit_imm;
        else if ((ext&0xfc7f)==0x4027) ++orbit_mul_long;
        else if (!(ext&0xe000)) ++orbit_reg;
    }
#endif
#ifdef CM5_LIVE_PROFILE
    if (n) live_software(pc,cpu->PC,n);
#endif
    return n!=0;
}
#endif

void (*m060_prepare(struct M68KState *cpu, bool allow_block))(void)
{
    struct m060_exec *e = &m060_live;
    if (e->halted) return 0;
    was_mapped = m060_enabled(cpu);
    m060_begin(e, cpu);
    struct m060_slot *s = lookup(cpu->PC);
    /* A previous scan may have found only one usable instruction.
     * This is a performance hint only: the single still gets the full
     * fetch, protection and byte checks, even after a remap. */
#ifdef CM5_CPU_TRIAL
    uint32_t mode=__atomic_load_n(&m060_lab_mode,__ATOMIC_ACQUIRE);
    if (mode==1) allow_block=false;
    e->baseline=mode<3;
    e->previous=mode<4;
    e->register_only=mode<5;
#else
    const unsigned mode=7;
#endif
    bool solo = s->bytes && s->pc == cpu->PC && s->solo==mode;
    if (allow_block && !solo && was_mapped && !e->depth && !cpu->THROTTLE &&
        !(cpu->SR & (SR_T0 | SR_T1)) && (cpu->CACR & CACR_IE)) {
        unsigned depth = (cpu->JIT_CONTROL >> JCCB_INSN_DEPTH) & JCCB_INSN_DEPTH_MASK;
        e->block_words = m060_block_limit(cpu->PC, depth);
    }
    bool scanned = e->block_words > 1;
    m060_compiling = true;
    bool ready = m060_dispatch(e, s, M68K_GetINSNLength, publish);
    m060_compiling = false;
    if (!ready) {
        finish();
        return 0;
    }
    s->solo = (solo || scanned) && !e->retry_block && !s->block && !e->tail_branch ? mode : 0;
    if (was_mapped) {
        SAMPLE(0,1);
        SAMPLE(1,e->block_words+!!e->tail_branch);
        if (e->block_words>1 || e->tail_branch) SAMPLE(2,1);
    }
    unsigned bucket=m060_bucket(cpu->PC);
    if (s->resident) m060_hot[bucket]=s;
    m060_cold[bucket]=(s->resident || m060_short_branch(e->op) ||
                       (mode>=7 ? m060_memory_move(e->op) : m060_direct_load(e->op))) ? 0 : cpu->PC|1u;
    m060_running = true;
    return (void (*)(void))((uintptr_t)s->code | 0x1000000000ULL);
}
