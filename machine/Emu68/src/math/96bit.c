#include <stdint.h>

#ifdef CM5_68060
#include "m060_extended.h"

/* Same reserved-register ABI as the extended load/store helpers.
 * packed contains FPCR in the high half and FPSR status in bits 15:8.
 * Bit zero identifies a unary operation. Return corrected status and
 * the low three bits of the selected vector (zero means no trap). */
static int signalling(uint64_t x)
{
    return (x & UINT64_C(0x7ff8000000000000)) == UINT64_C(0x7ff0000000000000) &&
           (x & UINT64_C(0x0007ffffffffffff)) != 0;
}

uint32_t M060_ArithmeticFrame(uint32_t raw[3], uint64_t src, uint64_t dst, uint32_t packed)
{
    uint32_t status = packed & 0xff00;
    if ((status & 0x2000) && (signalling(src) || (!(packed & 1) && signalling(dst))))
        status = (status & ~0x2000u) | 0x4000;
    uint32_t enabled = status & (packed >> 16);
    /* FPCR priority is descending bit order, not vector number. */
    unsigned code = enabled & 0x4000 ? 6 : enabled & 0x2000 ? 4 :
                    enabled & 0x1000 ? 5 : enabled & 0x0800 ? 3 :
                    enabled & 0x0400 ? 2 : enabled & 0x0200 ? 1 : 0;
    if (code) {
        uint16_t exponent = 0;
        uint64_t sig = 0;
        /* SNAN, OPERR and DZ supply the original source. The software
         * package reconstructs range errors. INEX has no valid operand. */
        if (!(code & 1))
            m060_store_ext(src, &exponent, &sig);
        raw[0] = ((uint32_t)exponent << 16) | 0xe000 | code;
        raw[1] = sig >> 32;
        raw[2] = sig;
    }
    return status | code;
}

#if defined(CM5_MMU_KERNEL) || defined(CM5_MMU_NATIVE)
#include "m060_arm.h"
extern bool m060_running;
#endif
uint64_t Load96bit(uintptr_t unused, uintptr_t base)
{
    (void)unused;
#if defined(CM5_MMU_KERNEL) || defined(CM5_MMU_NATIVE)
    uint8_t buf[12];
    if (m060_running) {
        if (!m060_extended(base, buf, M060_READ)) return 0;
        base = (uintptr_t)buf;
    }
#endif
    uint16_t se;
    uint64_t sig;
    __builtin_memcpy(&se, (void *)base, 2);
    __builtin_memcpy(&sig, (void *)(base + 4), 8);
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    se = __builtin_bswap16(se);
    sig = __builtin_bswap64(sig);
#endif
    unsigned mode = 0;
#ifdef __aarch64__
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    mode = (fpcr >> 22) & 3;
#endif
    return m060_load_ext(se, sig, mode);
}

void Store96bit(uint64_t bits, uintptr_t base)
{
    uint16_t se;
    uint64_t sig;
    m060_store_ext(bits, &se, &sig);
    uint32_t head = (uint32_t)se << 16;
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    head = __builtin_bswap32(head);
    sig = __builtin_bswap64(sig);
#endif
#if defined(CM5_MMU_KERNEL) || defined(CM5_MMU_NATIVE)
    if (m060_running) {
        uint8_t buf[12];
        __builtin_memcpy(buf, &head, 4);
        __builtin_memcpy(buf+4, &sig, 8);
        m060_extended(base, buf, M060_WRITE);
        return;
    }
#endif
    __builtin_memcpy((void *)base, &head, 4);
    __builtin_memcpy((void *)(base + 4), &sig, 8);
}
#else
#define unlikely(x)    __builtin_expect(!!(x), 0)

uint64_t Load96bit(uintptr_t __ignore, uintptr_t base)
{
    (void)__ignore;
    
    uint16_t exp = *(uint16_t *)base;
    uint64_t mant = *(uint64_t *)(base + 4);
    uint64_t ret;

    /* Load zero, positive or negative */
    if (unlikely((exp & 0x7fff) == 0 && mant == 0)) {
        return (uint64_t)exp << 48;
    }

    /* Load infinities */
    if (unlikely((exp & 0x7fff) == 0x7fff && (mant & 0x7fffffffffffffffULL) == 0)) {
        return ((uint64_t)exp << 48) & 0xfff0000000000000ULL;
    }

    /* Load NaN */
    if (unlikely((exp & 0x7fff) == 0x7fff && mant != 0)) {
        return ((uint64_t)exp << 48) | 0xffffffffffffULL;
    }

    /* Extract sign of the number */
    if (exp & 0x8000)
        ret = 0x8000000000000000ULL;
    else
        ret = 0;

    // Rescale exponent
    exp = ((exp & 0x7fff) - 0x3fff + 0x3ff) & 0x7ff;
    ret |= (uint64_t)exp << 52;   

    /* Insert mantissa */
    ret |= (mant >> 11) & 0xfffffffffffffULL;

    return ret;
}

void Store96bit(uint64_t value, uintptr_t base)
{
    uint32_t exp = (value & 0x8000000000000000ULL) >> 32;
    uint64_t mant = 0x8000000000000000ULL;

    /* Store zero, positive or negative */
    if (unlikely((value & 0x7fffffffffffffffULL) == 0))
    {
        *(uint64_t *)base = value;
        *(uint32_t *)(base + 8) = 0;
        return;
    }

    /* Store plus/minus infinity */
    if (unlikely((value & 0x7fffffffffffffffULL) == 0x7ff0000000000000ULL))
    {
        *(uint64_t *)base = value | 0x000f000000000000ULL;
        *(uint32_t *)(base + 8) = 0;
        return;
    }

    /* Store NaN */
    if (unlikely((value & 0x7ff0000000000000ULL) == 0x7ff0000000000000ULL && (value & 0x000fffffffffffff) != 0))
    {
        *(uint32_t *)base = ((value >> 32) | 0x000f0000ULL) & 0xffff0000;
        *(uint64_t *)(base + 4) = 0xffffffffffffffffULL;
        return;
    }

    exp |= (((value >> 52) & 0x7ff) - 0x3ff + 0x3fff) << 16;
    mant |= (value & 0x000fffffffffffffULL) << 11;

    *(uint32_t *)base = exp;
    *(uint64_t *)(base + 4) = mant;
}
#endif
