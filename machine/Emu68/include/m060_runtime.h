/* SPDX-License-Identifier: MPL-2.0 */
#ifndef M060_RUNTIME_H
#define M060_RUNTIME_H
#include "m060_mmu.h"
#include "M68k.h"

/* One CPU, one dispatch thread. Architectural state ends before the live IRQ
 * flags. Never roll back interrupts which arrived during an instruction. */
#define M060_ARCH_BYTES __builtin_offsetof(struct M68KState, INTF)
#define M060_WINDOW 32
struct m060_exec {
    uint8_t image[M060_WINDOW];
    struct m060_mmu mmu;
    struct M68KState *cpu;
    uint8_t before[M060_ARCH_BYTES];
    uint32_t pc, fault_address, fslw;
    uint32_t first, second;
    uint16_t exception, op;
    bool supervisor, halted;
    uint8_t function, fetched;
};
uint64_t m060_window(const struct m060_exec *, uint32_t, unsigned);
bool m060_fetch(struct m060_exec *, unsigned *, int (*)(uint16_t *));
void m060_begin(struct m060_exec *, struct M68KState *);
bool m060_finish(struct m060_exec *);
bool m060_frame(struct m060_exec *, unsigned type, uint32_t first, uint32_t second);
bool m060_operand(struct m060_exec *, uint32_t, uint8_t *, unsigned, enum m060_access);
bool m060_control(struct m060_exec *, uint16_t);
#ifdef CM5_MMU_KERNEL
extern struct m060_exec m060_live;
extern bool m060_compiling, m060_running;
uint64_t m060_code(uint32_t, unsigned);
void m060_reset(void);
void (*m060_prepare(struct M68KState *))(void);
void m060_done(void);
void m060_irq(struct M68KState *, unsigned);
static inline bool m060_enabled(const struct M68KState *cpu)
{
    return (cpu->TCR & 0x8020) || (cpu->DTT0 & 0x8004) == 0x8004 ||
           (cpu->DTT1 & 0x8004) == 0x8004;
}
#endif
#endif
