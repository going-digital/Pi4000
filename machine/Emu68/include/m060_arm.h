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
/* Supported scalar, SIMD, pair and single exclusive forms. Refuse
 * unknown atomics instead of treating them as ordinary indexed stores. */
static inline bool m060_supported(uint32_t op)
{
    unsigned size=op>>30, opc=(op>>22)&3;
    bool fp=op&(1u<<26);
    if ((op&0x3a000000)==0x28000000)
        return size<3 && (fp || size!=1 || (opc&1));
    if ((op&0x3f000000)==0x08000000)
        return !(op&0xa00000);
    if ((op&0x3a000000)!=0x38000000) return false;
    if (!(op&0x1000000) && (op&0x200000) && (op&0xc00)!=0x800) return false;
    if (fp) return opc<2 || !size;
    return opc<2 || size<2 || (size==2 && opc==2);
}
void m060_armop(struct m060_exec *, struct m060_regs *, uint32_t);
void m060_gateway(void);
bool m060_extended(uint32_t address, uint8_t *buf, enum m060_access access);
#endif
