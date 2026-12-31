/* SPDX-License-Identifier: MPL-2.0
 * Motorola extended storage to the JIT's binary64 register format.
 * Round once, including across the subnormal boundary. */
#ifndef EMU68_M060_EXTENDED_H
#define EMU68_M060_EXTENDED_H
#include <stdint.h>

static inline uint64_t m060_round(uint64_t n, unsigned shift, unsigned mode, int negative)
{
    /* ARM FPCR encoding: nearest, +inf, -inf, zero. */
    if (mode) {
        uint64_t q = shift >= 64 ? 0 : n >> shift;
        int discarded = shift >= 64 ? n != 0 : (q << shift) != n;
        return q + (discarded && mode == 1u + negative);
    }
    if (shift > 64)
        return 0;
    if (shift == 64)
        return n > (UINT64_C(1) << 63);
    uint64_t q = n >> shift;
    uint64_t rem = n - (q << shift);
    uint64_t half = UINT64_C(1) << (shift - 1);
    return q + (rem > half || (rem == half && (q & 1)));
}

static inline uint64_t m060_load_ext(uint16_t se, uint64_t sig, unsigned mode)
{
    const uint64_t sign = (uint64_t)(se & 0x8000) << 48;
    const uint64_t inf = UINT64_C(0x7ff0000000000000);
    int e = se & 0x7fff;
    if (e == 0x7fff) {
        uint64_t payload = sig & UINT64_C(0x7fffffffffffffff);
        return sign | inf | (payload >> 11) | (payload && !(payload >> 11));
    }
    if (!sig)
        return sign;
    unsigned leading = __builtin_clzll(sig);
    sig <<= leading;
    e -= 16383 + (int)leading;
    if (e > 1023)
        return sign | (inf - (mode && mode != 1u + !!sign));
    if (e < -1022)
        return sign | m060_round(sig, 11 + (-1022 - e), mode, !!sign);
    /* Include the integer bit so rounding can carry into the exponent. */
    return sign | (((uint64_t)(e + 1022) << 52) + m060_round(sig, 11, mode, !!sign));
}

static inline void m060_store_ext(uint64_t bits, uint16_t *se, uint64_t *sig)
{
    unsigned e = (bits >> 52) & 2047;
    uint64_t f = bits & UINT64_C(0xfffffffffffff);
    *se = (bits >> 48) & 0x8000;
    if (e == 2047) {
        *se |= 0x7fff;
        *sig = f ? ((f << 11) | (UINT64_C(1) << 63)) : 0;
    } else if (e) {
        *se |= e + 16383 - 1023;
        *sig = (UINT64_C(1) << 63) | (f << 11);
    } else if (f) {
        unsigned leading = __builtin_clzll(f);
        *se |= 16383 - 1074 + 63 - leading;
        *sig = f << leading;
    } else {
        *sig = 0;
    }
}
#endif
