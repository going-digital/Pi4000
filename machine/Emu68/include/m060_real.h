/* SPDX-License-Identifier: MPL-2.0 */
#ifndef M060_REAL_H
#define M060_REAL_H
#include <stdbool.h>
#include <stdint.h>

/* Motorola register format. The integer bit is explicit. The 16 unused
 * storage bits between exponent and mantissa are never part of a value. */
struct m060_real { uint64_t sig; uint16_t se; };
struct m060_result_fp {
    struct m060_real value, operand;
    uint32_t flags;
    unsigned vector;
};
enum { X_SNAN=0x4000, X_OPERR=0x2000, X_OVFL=0x1000, X_UNFL=0x800,
       X_DZ=0x400, X_INEX=0x200, X_UNSUP=0x10000 };
enum { X_N=0x8000000, X_Z=0x4000000, X_I=0x2000000, X_NAN=0x1000000 };

struct m060_result_fp m060_calculate(unsigned op, unsigned control,
                                     struct m060_real dst, struct m060_real src);
struct m060_result_fp m060_integer(struct m060_real, unsigned width, unsigned control);
struct m060_real m060_unpack(uint64_t, unsigned);
uint64_t m060_pack(struct m060_real, unsigned);
bool m060_unsupported(struct m060_real);
#endif
