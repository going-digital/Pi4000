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

/* MOVE encodes its destination mode and register in reversed order.
 * Reject illegal EAs before trying to fetch either extension. */
static inline int m060_bad_move(uint16_t op)
{
    unsigned src=op&63, dst=((op>>3)&56)|((op>>9)&7);
    return src>60 || dst>57 ||
        ((op>>12)==1 && ((src>>3)==1 || (dst>>3)==1));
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

/* MC68060UM 6.5 and table 6-11. Keep decoding separate from execution
   so unsupported forms never reach the 040 math helpers. */
enum m060_fp_action { FP_NATIVE, FP_UNIMPLEMENTED, FP_BAD_EA, FP_PACKED };

static inline enum m060_fp_action m060_fp_decode(uint16_t op, uint16_t ext)
{
    if ((op & 0xffc0) == 0xf240 && !(ext & 0xffc0))
        return FP_UNIMPLEMENTED; /* FScc, FDBcc, FTRAPcc */
    if ((op & 0xffc0) != 0xf200)
        return FP_NATIVE;
    if ((ext & 0xfc00) == 0x5c00)
        return FP_UNIMPLEMENTED; /* FMOVECR */
    if ((ext & 0xc800) == 0xc800)
        return FP_BAD_EA; /* dynamic FMOVEM.X */
    if ((op & 63) == 60) {
        unsigned fmt = (ext >> 10) & 7;
        if ((ext >> 13) == 2 && (fmt == 2 || fmt == 3))
            return FP_BAD_EA;
        if ((ext >> 13) == 4 && (fmt & (fmt-1)))
            return FP_BAD_EA;
    }
    if ((ext & 0xfc00) == 0x6c00 || (ext & 0xfc00) == 0x7c00)
        return FP_PACKED; /* FMOVE out, static or dynamic k factor */
    if (ext & 0xa000)
        return FP_NATIVE;
    switch (ext & 127) {
    case 0x02: case 0x06: case 0x08: case 0x09: case 0x0a:
    case 0x0c: case 0x0d: case 0x0e: case 0x0f:
    case 0x10: case 0x11: case 0x12: case 0x14: case 0x15: case 0x16:
    case 0x19: case 0x1c: case 0x1d: case 0x1e: case 0x1f:
    case 0x21: case 0x25: case 0x26:
    case 0x30: case 0x31: case 0x32: case 0x33:
    case 0x34: case 0x35: case 0x36: case 0x37:
        return FP_UNIMPLEMENTED;
    default:
        return (ext & 0xfc00) == 0x4c00 ? FP_PACKED : FP_NATIVE;
    }
}

static inline unsigned m060_fp_bytes(uint16_t op, uint16_t ext)
{
    static const uint8_t sizes[8] = {4,4,12,12,2,8,1,12};
    if ((op & 0xff80) == 0xf300) return 12;
    if ((op & 0xffc0) == 0xf240) return 1;
    if ((ext & 0xc000) == 0x8000)
        return 4 * __builtin_popcount((ext >> 10) & 7);
    if ((ext & 0xc000) == 0xc000)
        return 12 * __builtin_popcount(ext & 255);
    return sizes[(ext >> 10) & 7];
}
#endif
