/* SPDX-License-Identifier: MPL-2.0 */
#ifndef M060_ARM_H
#define M060_ARM_H
#include "m060_runtime.h"
struct m060_regs {
    uint64_t x[32], fp[32][2], flags, fpsr, fpcr;
};
static inline bool m060_memory_op(uint32_t op)
{
    /* Exclude host stack and PC-relative literal loads. */
    return (op & 0x0a000000) == 0x08000000 && ((op >> 5) & 31) != 31 &&
           (op & 0x3b000000) != 0x18000000;
}
void m060_armop(struct m060_exec *, struct m060_regs *, uint32_t);
void m060_gateway(void);
bool m060_extended(uint32_t address, uint8_t *buf, enum m060_access access);
#endif
