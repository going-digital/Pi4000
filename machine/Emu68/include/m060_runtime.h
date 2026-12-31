/* SPDX-License-Identifier: MPL-2.0 */
#ifndef M060_RUNTIME_H
#define M060_RUNTIME_H
#include "m060_mmu.h"
#include "M68k.h"

/* One CPU, one dispatch thread. Architectural state ends before the live IRQ
 * flags. Never roll back interrupts which arrived during an instruction. */
#define M060_ARCH_BYTES __builtin_offsetof(struct M68KState, INTF)
#define M060_WINDOW 32
/* MOVEM has up to 16 operands, each may straddle a page. */
#define M060_WRITES 32
#define M060_RETRIES 16
struct m060_write {
    uint32_t pa, va;
    uint8_t data[4], size, length, later;
};
/* Keep completed bus cycles tied to their access-error frame. */
struct m060_retry {
    struct m060_write done[M060_WRITES], reads[M060_WRITES];
    unsigned nread;
    uint8_t fetched, image[M060_WINDOW];
    uint32_t frame, pc;
    uint16_t op;
    unsigned count;
    bool ready, supervisor;
};
enum { M060_IC_INVALIDATE=1, M060_DC_PUSH=2, M060_DC_INVALIDATE=4 };
struct m060_cache_event { uint32_t base, mask, actions; };
/* An unaligned instruction window can touch three physical lines. */
#define M060_LINES (M060_WINDOW/16+1)
struct m060_slot {
    uint32_t lines[M060_LINES];
    uint32_t *code, pc;
    uint8_t bytes;
    bool block, resident;
    uint8_t solo; /* Trial mode that found no suffix, zero to rescan. */
    uint8_t image[M060_WINDOW];
};
void m060_evict(const struct m060_cache_event *, struct m060_slot *, unsigned);
struct m060_exec {
#ifdef CM5_CPU_TRIAL
    bool baseline, previous, register_only;
#endif
    struct m060_cache_event cache;
    uint32_t lines[M060_LINES];
    struct m060_retry retry[M060_RETRIES];
    unsigned depth;
    struct m060_write writes[M060_WRITES], reads[M060_WRITES];
    unsigned nread;
    unsigned count;
    bool trace, inhibit_irq, retry_block;
    uint32_t entry_sp;
    uint8_t reserved[8], reservation;
    uint32_t exclusive_va;
    /* Return 1 on success, 0 on contention, -1 for a serialized bus. */
    int (*compare_exchange)(uint32_t, unsigned, const uint8_t *, const uint8_t *);
    uint8_t image[M060_WINDOW];
    struct m060_mmu mmu;
    struct M68KState *cpu;
    uint8_t before[M060_ARCH_BYTES];
    uint32_t pc, fault_address, fslw;
    uint32_t first, second;
    uint16_t exception, op, tail_branch;
    bool supervisor, halted;
    uint8_t function, fetched;
    unsigned block_words;
};
uint64_t m060_window(const struct m060_exec *, uint32_t, unsigned);
bool m060_fetch(struct m060_exec *, unsigned *, int (*)(uint16_t *));
bool m060_dispatch(struct m060_exec *, struct m060_slot *, int (*)(uint16_t *),
                   bool (*)(struct m060_slot *, uint32_t));
bool m060_exclusive(struct m060_exec *, uint32_t, uint8_t *, unsigned);
bool m060_interrupt(struct m060_exec *, unsigned);
void m060_begin(struct m060_exec *, struct M68KState *);
bool m060_finish(struct m060_exec *);
bool m060_frame(struct m060_exec *, unsigned type, uint32_t first, uint32_t second);
bool m060_operand(struct m060_exec *, uint32_t, uint8_t *, unsigned, enum m060_access);
const uint8_t *m060_block_ram(uint32_t, unsigned);
bool m060_control(struct m060_exec *, uint16_t);
#ifdef CM5_MMU_KERNEL
extern struct m060_exec m060_live;
extern bool m060_compiling, m060_running;
uint64_t m060_code(uint32_t, unsigned);
void m060_reset(void);
void (*m060_prepare(struct M68KState *, bool))(void);
void m060_done(void);
#if defined(CM5_060_HYBRID) && defined(CM5_STRICT_FP)
bool m060_try_fp(struct M68KState *);
#endif
void m060_irq(struct M68KState *, unsigned);
static inline bool m060_enabled(const struct M68KState *cpu)
{
    return (cpu->TCR & 0x8020) || (cpu->DTT0 & 0x8004) == 0x8004 ||
           (cpu->DTT1 & 0x8004) == 0x8004;
}
#endif
#endif
