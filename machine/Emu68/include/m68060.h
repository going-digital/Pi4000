/* SPDX-License-Identifier: MPL-2.0 */
#ifndef EMU68_M68060_H
#define EMU68_M68060_H
#include <stdint.h>

/* MC68060UM sections 3, 5, 7 and appendix C. Full part, synthetic rev 0. */
#define M060_PCR_RESET 0x04300000u
#define M060_PCR_WRITE 0x83u
#define M060_DFP_BIT 1
#define M060_BUSCR_WRITE 0xa0000000u
#define M060_CACR_READBACK 0xf880e000u
#define VECTOR_UNIMPLEMENTED_INTEGER (61 * 4)

/* Exceptions release the two software locks and capture their old state. */
static inline uint32_t m060_shadow_locks(uint32_t buscr)
{
    return (buscr & M060_BUSCR_WRITE) >> 1;
}

static inline int m060_removed0(uint16_t op)
{
    unsigned ea = op & 63;
    /* MOVEP, CAS2.W/L, CMP2/CHK2.B/W/L (control modes only). */
    return (op & 0xf138) == 0x0108 || op == 0x0cfc || op == 0x0efc ||
        ((op & 0xf9c0) == 0x00c0 && (op & 0x600) != 0x600 &&
         ((ea >= 16 && ea < 24) || (ea >= 40 && ea <= 59)));
}

static inline int m060_muldiv(uint16_t op)
{
    unsigned ea = op & 63;
    return (op & 0xff80) == 0x4c00 && (ea < 8 || (ea >= 16 && ea <= 60));
}

/* Two destination registers alone do not imply a 64-bit dividend. */
static inline int m060_wide_operand(uint16_t extension)
{
    return (extension & 0x0400) != 0;
}

static inline int m060_plpa(uint16_t op)
{
    return (op & 0xffb8) == 0xf588;
}
#endif
