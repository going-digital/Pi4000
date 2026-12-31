/*
    Copyright © 2019 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#include "support.h"
#include "M68k.h"
#include "RegisterAllocator.h"
#include "EmuFeatures.h"
#include "lists.h"
#include "tlsf.h"
#include "math/libm.h"
#include "cache.h"
#ifdef CM5_68060
#include "m060_boundary.h"
#endif
#ifdef CM5_68060
#include "m68060_fp.h"
#ifdef CM5_STRICT_FP
#include "m060_precision.h"
extern bool m060_compiling;
#endif
#endif

extern uint8_t reg_Load96;
extern uint8_t reg_Save96;
extern uint32_t val_FPIAR;

uint64_t Load96bit(uintptr_t __ignore, uintptr_t base);
void Store96bit(uint64_t value, uintptr_t base);

/* The host accumulates sticky exceptions. For a run of N register
 * operations, collect 1..N-1 together and N separately. The latter
 * replaces status but retains the accrued bits from the prefix.
 *
 * Link a pair only once a third operation is actually being emitted.
 * A truncated translation therefore always ends with a full status
 * update. Never cross a guest memory access, helper or side exit. */
static inline uint8_t begin_arithmetic(struct TranslatorContext *ctx, uint16_t op, uint16_t ext, uint8_t dst)
{
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    struct FPBatch *batch = &ctx->tc_FPBatch;
    batch->eligible = op == 0xf200 && !(ext & 0x4000);
    int adjacent = batch->eligible && batch->next == ctx->tc_M68kCodePtr &&
                   ctx->tc_CodePtr == batch->end;
    /* An exact prefix already left the host FPSR clear. In that case
     * skip the redundant MSR even for a two-operation sequence. */
    if (adjacent)
        *batch->clean = cbz(batch->flags, batch->end - batch->clean + 1);
    if (adjacent && batch->pending.address) {
        /* Activate the preceding pair. With any FP exception enabled
         * the test falls through to the original per-op path. */
        batch->pending.address[0] = batch->pending.test;
        batch->pending.address[1] = batch->pending.skip;
    }
    batch->pending = batch->last;
    if (!adjacent)
        batch->pending.address = NULL;

    EMIT(ctx, msr(31, 3, 3, 4, 4, 1)); /* MSR FPSR, XZR */
    uint8_t old = RA_AllocFPURegister(ctx);
    EMIT(ctx, fcpyd(old, dst));
    return old;
#else
    (void)ctx;
    (void)op;
    (void)ext;
    (void)dst;
    return 0xff;
#endif
}

#ifdef CM5_68060
/* FCMP against zero alone loses the sign of -0 and cannot distinguish
 * infinities. Compare the unsigned magnitude with the infinity encoding. */
static inline void arithmetic_class(struct TranslatorContext *ctx, uint8_t status, uint8_t dst)
{
    uint8_t bits = RA_AllocARMRegister(ctx);
    EMIT(ctx, mov_simd_to_reg(bits, dst, TS_S, 1), lsr(bits, bits, 31),
         bfi(status, bits, FPSRB_N, 1),
         mov_simd_to_reg(bits, dst, TS_D, 0), lsl64(bits, bits, 1),
         eor64_immed(bits, bits, 11, 11, 1), cbnz_64(bits, 2),
         orr_immed(status, status, 1, 32 - FPSRB_I));
    RA_FreeARMRegister(ctx, bits);
}
#endif

#if defined(CM5_68060) && !defined(CM5_FAST_FP)
extern uint32_t M060_ArithmeticFrame(uint32_t *, uint64_t, uint64_t, uint32_t);

/* BSUN faults at the signalling branch itself, before its predicate
 * is evaluated. The handler must clear NAN or advance the saved PC. */
static void check_bsun(struct TranslatorContext *ctx)
{
    EMIT_FlushPC(ctx);
    uint8_t status = RA_ModifyFPSR(ctx);
    uint8_t control = RA_GetFPCR(ctx);
    uint8_t base = RA_GetCTX(ctx);
    RA_ModifyCC(ctx);
    uint32_t *ordered = ctx->tc_CodePtr++;
    EMIT(ctx, bic_immed(status, status, 8, 24), orr_immed(status, status, 1, 17),
         orr_immed(status, status, 1, 25));
    uint32_t *masked = ctx->tc_CodePtr++;
    unsigned raw = __builtin_offsetof(struct M68KState, FPException);
    EMIT(ctx, mov_immed_u16(0, 0xe000, 0),
         str_offset(base, 0, raw), str_offset(base, 31, raw+4), str_offset(base, 31, raw+8),
         str_offset(base, 0, __builtin_offsetof(struct M68KState, FPFrame)),
         str_offset(base, 31, __builtin_offsetof(struct M68KState, FPActive)),
         mov_reg_to_simd(REG_FPIAR, REG_PC));
    EMIT_Exception(ctx, 48 * 4, 0);
    uint32_t saved = val_FPIAR;
    val_FPIAR = ~0u;
    EMIT_LocalExit(ctx, 0);
    val_FPIAR = saved;
    *ordered = tbz(status, FPSRB_NAN, ctx->tc_CodePtr - ordered);
    *masked = tbz(control, FPSRB_BSUN, ctx->tc_CodePtr - masked);
}

/* Reached only for nonzero host flags. The helper is integer-only and
 * uses the same register convention as Load96bit. Keep the original
 * destination across the call, including when it aliases the source. */
static void arithmetic_exception(struct TranslatorContext *ctx, uint8_t status, uint8_t control,
                                 uint8_t dst, uint8_t src, uint8_t old, unsigned bytes, int unary, uint8_t post_ea)
{
    uint32_t val = (uintptr_t)M060_ArithmeticFrame;
    EMIT(ctx, ubfx(0, control, 8, 8));
    uint32_t *masked = ctx->tc_CodePtr++;
    EMIT(ctx, mov_simd_to_reg(0, CTX_POINTER),
         add64_immed(0, 0, __builtin_offsetof(struct M68KState, FPException)),
         mov_simd_to_reg(1, src == dst ? old : src, TS_D, 0),
         mov_simd_to_reg(2, old, TS_D, 0),
         unary ? orr_immed(3, status, 1, 0) : bic_immed(3, status, 1, 0),
         bfi(3, control, 16, 16),
         stp64_preindex(31, 2, 30, -16),
         mov_immed_u16(30, val & 65535, 0), movk_immed_u16(30, val >> 16, 1),
         orr64_immed(30, 30, 25, 25, 1), blr(30),
         ldp64_postindex(31, 2, 30, 16),
         ubfx(1, 0, 8, 8), bfi(status, 1, 8, 8), ubfx(0, 0, 0, 3));
    uint32_t *disabled = ctx->tc_CodePtr++;
    if (post_ea == 0xff) {
        /* Even codes suppress destination writeback. Odd codes leave
         * the default result and condition codes for the support package. */
        EMIT(ctx, tbnz(0, 0, 3), fmov_from_reg(dst, 2));
        uint32_t *unchanged = ctx->tc_CodePtr++;
        EMIT(ctx, fcmpzd(dst));
        EMIT_GetFPUFlags(ctx, status);
        arithmetic_class(ctx, status, dst);
        *unchanged = b(ctx->tc_CodePtr - unchanged);
    }
    EMIT(ctx, mov_simd_to_reg(1, CTX_POINTER), mov_immed_u16(2, 0xe000, 0),
         str_offset(1, 2, __builtin_offsetof(struct M68KState, FPFrame)),
         str_offset(1, 31, __builtin_offsetof(struct M68KState, FPActive)));
    if (post_ea == 0xff) {
        EMIT_ArithmeticExit(ctx, bytes);
    } else {
        /* FMOVE OUT has already committed its result. Format 3 saves
         * the next PC and the effective address of the completed store. */
        EMIT(ctx, lsl(1, 0, 2), add_immed(1, 1, 48 * 4), orr_immed(1, 1, 2, 20),
             mov_reg_to_simd(REG_FPIAR, REG_PC), add_immed(REG_PC, REG_PC, bytes));
        EMIT_PendingFP(ctx, 1, post_ea);
        uint32_t saved = val_FPIAR;
        val_FPIAR = ~0u;
        EMIT_LocalExit(ctx, 1);
        val_FPIAR = saved;
    }
    *disabled = cbz(0, ctx->tc_CodePtr - disabled);
    *masked = cbz(0, ctx->tc_CodePtr - masked);
}
#endif

static inline void finish_arithmetic(struct TranslatorContext *ctx, uint8_t precision, uint8_t dst,
                                     uint8_t src, uint8_t old, unsigned bytes, int unary, uint8_t post_ea)
{
    (void)src;
    (void)old;
    (void)bytes;
    (void)unary;
    (void)post_ea;
    if (precision == 4)
        EMIT(ctx, fcvtsd(dst, dst), fcvtds(dst, dst));
#ifdef CM5_68060
    if (!precision) {
        uint8_t control = RA_GetFPCR(ctx);
        EMIT(ctx, tbz(control, 6, 4), tbnz(control, 7, 3),
             fcvtsd(dst, dst), fcvtds(dst, dst));
    }
#ifndef CM5_FAST_FP
    /* Status is per instruction, accrued exceptions are sticky.
     * ARM IOC, DZC, OFC, UFC, IXC -> Motorola status and accrued bits.
     * No test here may overwrite the integer condition codes. */
    uint8_t status = RA_ModifyFPSR(ctx);
    uint8_t flags = RA_AllocARMRegister(ctx);
    struct FPBatch *batch = &ctx->tc_FPBatch;
    batch->next = NULL;
    uint8_t control = RA_GetFPCR(ctx);
    if (batch->eligible) {
        batch->flags = flags;
        batch->last.test = ubfx(flags, control, 8, 8);
        batch->last.address = ctx->tc_CodePtr;
        EMIT(ctx, nop(), nop());
        batch->next = ctx->tc_M68kCodePtr + 2;
    }
    EMIT(ctx, mrs(flags, 3, 3, 4, 4, 1), bic_immed(status, status, 8, 24));
    batch->clean = ctx->tc_CodePtr++;
    static const uint8_t bits[] = {FPSRB_OPERR, FPSRB_DZ, FPSRB_OVFL, FPSRB_UNFL, FPSRB_INEX2};
    static const uint8_t accrued[] = {7, 4, 6, 5, 3};
    for (unsigned i = 0; i < 5; ++i) {
        EMIT(ctx, tbz(flags, i, 3),
             orr_immed(status, status, 1, 32 - bits[i]),
             orr_immed(status, status, 1, 32 - accrued[i]));
    }
    arithmetic_exception(ctx, status, control, dst, src, old, bytes, unary, post_ea);
    if (post_ea == 0xff) RA_FreeFPURegister(ctx, old);
    batch->end = ctx->tc_CodePtr;
    *batch->clean = cbz(flags, batch->end - batch->clean);
    /* From the second gate word, jump over status and the next clear.
     * All allocator loads precede the gate on both paths. */
    if (batch->eligible)
        batch->last.skip = cbz(flags, batch->end - batch->last.address);
    RA_FreeARMRegister(ctx, flags);
#endif
#endif
}

void get_Load96(struct TranslatorContext *ctx)
{
    if (reg_Load96 == 0xff) {
        reg_Load96 = RA_AllocARMRegister(ctx);
        uint32_t val = (uintptr_t)Load96bit;
        EMIT_LoadImmediate(ctx, reg_Load96, val);
        EMIT(ctx, 
            orr64_immed(reg_Load96, reg_Load96, 25, 25, 1)
        );
    }
}

void get_Save96(struct TranslatorContext *ctx)
{
    if (reg_Save96 == 0xff) {
        reg_Save96 = RA_AllocARMRegister(ctx);
        uint32_t val = (uintptr_t)Store96bit;
        EMIT_LoadImmediate(ctx, reg_Save96, val);
        EMIT(ctx, 
            orr64_immed(reg_Save96, reg_Save96, 25, 25, 1)
        );
    }
}

enum {
    C_PI = 0,
    C_PI_2,
    C_PI_4,
    C_1_PI,
    C_2_PI,
    C_2_SQRTPI,
    C_1_2PI,
    C_SQRT2,
    C_SQRT1_2,
    C_0_5,
    C_1_5,
    C_LOG10_2 = 0x0b,
    C_E,
    C_LOG2E,
    C_LOG10E,
    C_ZERO,
    C_SIN_COEFF = 0x10,  /* 21-poly for sine approximation - error margin within double precision */
    C_COS_COEFF = 0x20,  /* 20-poly for cosine approximation -error margin within double precision */

    C_SIN_COEFF_SINGLE = 0x1a,
    C_COS_COEFF_SINGLE = 0x2a,

    C_LN2 = 0x30,
    C_LN10,
    C_10P0,
    C_10P1,
    C_10P2,
    C_10P4,
    C_10P8,
    C_10P16,
    C_10P32,
    C_10P64,
    C_10P128,
    C_10P256,
    C_10P512,
    C_10P1024,
    C_10P2048,
    C_10P4096,

    C_TWO54,
    C_LN2HI,
    C_LN2LO,
    C_LG1,
    C_LG2,
    C_LG3,
    C_LG4,
    C_LG5,
    C_LG6,
    C_LG7
};

static double const __attribute__((used)) constants[128] = {
    [C_PI] =        3.14159265358979323846264338327950288, /* Official */
    [C_PI_2] =      1.57079632679489661923132169163975144,
    [C_PI_4] =      0.785398163397448309615660845819875721,
    [C_1_PI] =      0.318309886183790671537767526745028724,
    [C_2_PI] =      0.636619772367581343075535053490057448,
    [C_2_SQRTPI] =  1.12837916709551257389615890312154517,
    [C_1_2PI] =     0.1591549430918953357688837633725143620,
    [C_SQRT2] =     1.41421356237309504880168872420969808,
    [C_SQRT1_2] =   0.707106781186547524400844362104849039,
    [C_0_5] =       0.5,
    [C_1_5] =       1.5,
    [C_LOG10_2] =   0.301029995663981195214, /* Official - Log10(2) */
    [C_E] =         2.71828182845904523536028747135266250,                /* Official */
    [C_LOG2E] =     1.44269504088896340735992468100189214,            /* Official */
    [C_LOG10E] =    0.434294481903251827651128918916605082,           /* Official */
    [C_ZERO] =      0.0,                /* Official */

    /* Polynom coefficients for sin(x*Pi), x=0..0.5*/

    [C_SIN_COEFF] = -2.11100178050346585936E-5,
                    4.65963708473294521719E-4,
                    -7.37035513524020578156E-3,
                    8.21458769726032277098E-2,
                    -5.99264528627362954518E-1,
                    2.55016403985097679243,
                    -5.16771278004952168888,
                    3.14159265358979102647,

    /* Reduced number of polynom coefficients for sin(x*Pi), x=0..0.5 */

    [C_SIN_COEFF_SINGLE] =
                    7.74455095806670556524E-2,
                    -5.98160819620617657839E-1,
                    2.55005088882843729408,
                    -5.1677080762924026306,
                    3.14159259939191476447,

    /* Polynom coefficients for cos(x*Pi), x=0..0.5 */

    [C_COS_COEFF] = 4.15383875943350535407E-6,
                    -1.04570624685965272291E-4,
                    1.92955784205552168426E-3,
                    -2.58068890507489103003E-2,
                    2.35330630164104256943E-1,
                    -1.33526276884550367708,
                    4.05871212641655666324,
                    -4.93480220054467742126,
                    9.99999999999999997244E-1,

    /* Reduced number of polynom coefficients for cos(x*Pi), x=0..0.5 */
    [C_COS_COEFF_SINGLE] =
                    2.20485796302921884119E-1,
                    -1.33223541188749370639,
                    4.058461009872062766402,
                    -4.93479497666537363458,
                    9.99999967245121125386E-1,

    [C_LN2] =       0.693147180559945309417232121458176568,              /* Official */
    [C_LN10] =      2.30258509299404568401799145468436421,             /* Official */
    [C_10P0] =      1.0,                /* Official */
    [C_10P1] =      1E1,                /* Official */
    [C_10P2] =      1E2,                /* Official */
    [C_10P4] =      1E4,                /* Official */
    [C_10P8] =      1E8,                /* Official */
    [C_10P16] =     1E16,               /* Official */
    [C_10P32] =     1E32,               /* Official */
    [C_10P64] =     1E64,               /* Official */
    [C_10P128] =    1E128,              /* Official */
    [C_10P256] =    1E256,              /* Official */
    [C_10P512] = __builtin_inf(), /* exceeds binary64 range */
    [C_10P1024] = __builtin_inf(), /* exceeds binary64 range */
    [C_10P2048] = __builtin_inf(), /* exceeds binary64 range */
    [C_10P4096] = __builtin_inf(), /* exceeds binary64 range */

    [C_TWO54] =     1.80143985094819840000e+16,
    [C_LN2HI] =     6.93147180369123816490e-01,
    [C_LN2LO] =     1.90821492927058770002e-10,

    [C_LG1] =       6.666666666666735130e-01,
    [C_LG2] =       3.999999999940941908e-01,
    [C_LG3] =       2.857142874366239149e-01,
    [C_LG4] =       2.222219843214978396e-01,
    [C_LG5] =       1.818357216161805012e-01,
    [C_LG6] =       1.531383769920937332e-01,
    [C_LG7] =       1.479819860511658591e-01,
};

typedef union 
{
    uint8_t  c[12];
    uint32_t i[3];
} packed_t;

double my_pow10(int exp);
int my_log10(double v);

double PackedToDouble(packed_t value)
{
    double ret = 0.0;
    int exp = 0;
    uint64_t integer = 0;

    for (int i=4; i < 12; i++)
    {
        integer = integer * 10 + (value.c[i] >> 4);
        integer = integer * 10 + (value.c[i] & 0x0f);
    }

    ret = (double)(value.c[3] & 0x0f) + (double)integer / 1e16;
    exp = 100 * (value.c[0] & 0x0f) + 10 * (value.c[1] >> 4) + (value.c[1] & 0x0f);

    if (value.c[0] & 0x80)
        ret = -ret;
    if (value.c[0] & 0x40)
        exp = -exp;

    ret = ret * exp10(exp);

    return ret;
}

packed_t DoubleToPacked(double value, int k)
{
    k = ((int8_t)k << 1) >> 1;

    int exp = 0;
    packed_t ret;
    uint8_t c;

    ret.i[0] = 0;
    ret.i[1] = 0;
    ret.i[2] = 0;

    int prec = k > 0 ? k - 1 : 4 - k;

    if (value < 0)
    {
        value = -value;
        ret.c[0] |= 0x80;
    }

    if (prec > 16)
        prec = 16;

    exp = my_log10(value);
    value /= my_pow10(exp);

    c = (int)value;
    ret.c[3] = c;

    for(int i=0; i < prec; i++)
    {
        value = (value - c) * 10;
        c = (int)value;
        if (i & 1)
            ret.c[4 + (i >> 1)] |= c;
        else
            ret.c[4 + (i >> 1)] |= c << 4;
    }

    if (exp < 0) {
        exp = -exp;
        ret.c[0] |= 0x40;
    }

    ret.c[1] = exp % 10;
    exp /= 10;
    ret.c[1] |= (exp % 10) << 4;
    exp /= 10;
    ret.c[0] |= exp % 10;
    exp /= 10;
    
    if (exp != 0) {
        ret.c[2] |= (exp) << 4;
    }

    return ret;
}

/*
    Returns reminder of absolute double number divided by 2, i.e. for any number it calculates result
    of number mod 2. Used by trigonometric functions
*/
double TrimDoubleRange(double a)
{
    union {
        uint64_t i;
        uint32_t i32[2];
        double d;
    } n, out;

    n.d = a;

    uint32_t exp = (n.i32[0] >> 20) & 0x7ff;
    uint64_t man = n.i & 0x000fffffffffffffULL;

    if (man && exp > 0x3ff && exp < (0x3ff + 52))
    {
        man = (man << (exp - 0x3ff)) & 0x001fffffffffffffULL;
        exp = 0x3ff;

        if (man) {
            int d = __builtin_clzll(man) - 11;

            if (d) {
                man = (man << (d)) & 0x000fffffffffffffULL;
                exp = exp - d;
            }
        }
        else
        {
            exp=0;
        }
    }
    else if (!man && exp > 0x3ff)
    {
        exp = 0;
    }

    out.i = man & ~0x0010000000000000ULL;
    out.i32[0] |= exp << 20;

    return out.d;
}

#if 0
void PolySine(void);
void  __attribute__((used)) stub_PolySine(void)
{
    __asm__ volatile(
        "   .align 4                \n"
        "   .globl PolySine         \n"
        "PolySine:                  \n"
        "   stp d1, d2, [sp, #-16]! \n"
        "   str d3, [sp, #-8]!      \n"
        "   str x0, [sp, #-8]!      \n"
        "   ldr x0,=constants       \n"
        "   ldp d1, d2, [x0, %0]    \n"
        "   fmul d3, d0, d0         \n"
        "   fmadd d2, d1, d3, d2    \n"
        "   ldr d1, [x0, %0+16]     \n"
        "   fmadd d1, d2, d3, d1    \n"
        "   ldr d2, [x0, %0+24]     \n"
        "   fmadd d2, d1, d3, d2    \n"
        "   ldr d1, [x0, %0+32]     \n"
        "   fmadd d1, d2, d3, d1    \n"
        "   ldr d2, [x0, %0+40]     \n"
        "   fmadd d2, d1, d3, d2    \n"
        "   ldr d1, [x0, %0+48]     \n"
        "   fmadd d1, d2, d3, d1    \n"
        "   ldr d2, [x0, %0+56]     \n"
        "   fmadd d2, d1, d3, d2    \n"
        "   fmul d0, d2, d0         \n"
        "   ldr x0, [sp], 8         \n"
        "   ldr d3, [sp], 8         \n"
        "   ldp d1, d2, [sp], 16    \n"
        "   ret                     \n"
        "   .ltorg                  \n"::"i"(C_SIN_COEFF*8)
    );
}

void PolySineSingle(void);
void  __attribute__((used)) stub_PolySineSingle(void)
{
    __asm__ volatile(
        "   .align 4                \n"
        "   .globl PolySineSingle   \n"
        "PolySineSingle:            \n"
        "   stp d1, d2, [sp, #-16]! \n"
        "   str d3, [sp, #-8]!      \n"
        "   str x0, [sp, #-8]!      \n"
        "   ldr x0,=constants       \n"
        "   ldp d1, d2, [x0, %0]    \n"
        "   fmul d3, d0, d0         \n"
        "   fmadd d2, d1, d3, d2    \n"
        "   ldr d1, [x0, %0+16]     \n"
        "   fmadd d1, d2, d3, d1    \n"
        "   ldr d2, [x0, %0+24]     \n"
        "   fmadd d2, d1, d3, d2    \n"
        "   ldr d1, [x0, %0+32]     \n"
        "   fmadd d1, d2, d3, d1    \n"
        "   fmul d0, d1, d0         \n"
        "   ldr x0, [sp], 8         \n"
        "   ldr d3, [sp], 8         \n"
        "   ldp d1, d2, [sp], 16    \n"
        "   ret                     \n"
        "   .ltorg                  \n"::"i"(C_SIN_COEFF_SINGLE*8)
    );
}

void PolyCosine(void);
void  __attribute__((used)) stub_PolyCosine(void)
{
    __asm__ volatile(
        "   .align 4                \n"
        "   .globl PolyConsine      \n"
        "PolyCosine:                \n"
        "   stp d1, d2, [sp, #-16]! \n"
        "   str x0, [sp, #-8]!      \n"
        "   ldr x0,=constants       \n"
        "   fmul d2, d0, d0         \n"
        "   ldp d0, d1, [x0, %0]    \n"
        "   fmadd d1, d0, d2, d1    \n"
        "   ldr d0, [x0, %0+16]     \n"
        "   fmadd d0, d1, d2, d0    \n"
        "   ldr d1, [x0, %0+24]     \n"
        "   fmadd d1, d0, d2, d1    \n"
        "   ldr d0, [x0, %0+32]     \n"
        "   fmadd d0, d1, d2, d0    \n"
        "   ldr d1, [x0, %0+40]     \n"
        "   fmadd d1, d0, d2, d1    \n"
        "   ldr d0, [x0, %0+48]     \n"
        "   fmadd d0, d1, d2, d0    \n"
        "   ldr d1, [x0, %0+56]     \n"
        "   fmadd d1, d0, d2, d1    \n"
        "   ldr d0, [x0, %0+64]     \n"
        "   fmadd d0, d1, d2, d0    \n"
        "   ldr x0, [sp], 8         \n"
        "   ldp d1, d2, [sp], 16    \n"
        "   ret                     \n"
        "   .ltorg                  \n"::"i"(C_COS_COEFF*8)
    );
}

void PolyCosineSingle(void);
void  __attribute__((used)) stub_PolyCosineSingle(void)
{
    __asm__ volatile(
        "   .align 4                \n"
        "   .globl PolyCosineSingle \n"
        "PolyCosineSingle:          \n"
        "   stp d1, d2, [sp, #-16]! \n"
        "   str x0, [sp, #-8]!      \n"
        "   ldr x0,=constants       \n"
        "   fmul d2, d0, d0         \n"
        "   ldp d0, d1, [x0, %0]    \n"
        "   fmadd d1, d0, d2, d1    \n"
        "   ldr d0, [x0, %0+16]     \n"
        "   fmadd d0, d1, d2, d0    \n"
        "   ldr d1, [x0, %0+24]     \n"
        "   fmadd d1, d0, d2, d1    \n"
        "   ldr d0, [x0, %0+32]     \n"
        "   fmadd d0, d1, d2, d0    \n"
        "   ldr x0, [sp], 8         \n"
        "   ldp d1, d2, [sp], 16    \n"
        "   ret                     \n"
        "   .ltorg                  \n"::"i"(C_COS_COEFF_SINGLE*8)
    );
}
#endif

enum FPUOpSize {
    SIZE_L = 0,
    SIZE_S = 1,
    SIZE_X = 2,
    SIZE_P = 3,
    SIZE_W = 4,
    SIZE_D = 5,
    SIZE_B = 6,
    SIZE_Pdyn = 7,
};

uint8_t FPUDataSize[] = {
    [SIZE_L] = 4,
    [SIZE_S] = 4,
    [SIZE_X] = 12,
    [SIZE_P] = 12,
    [SIZE_Pdyn] = 12,
    [SIZE_W] = 2,
    [SIZE_D] = 8,
    [SIZE_B] = 1
};

int FPSR_Update_Needed(uint16_t *ptr, int level)
{
    int cnt = 0;

    /* Break on recursion level too high */
    if (level > 10) {
        return 1;
    } 

    while((cache_read_16(ICACHE, (uintptr_t)ptr) & 0xfe00) != 0xf200)
    {
        if (cnt++ > 200)
            return 1;
        if (M68K_IsBranch(ptr))
        {
            ptr = M68K_TryFollowBranch(ptr);
            if (ptr != NULL)
                continue;
            else
                return 1;
        }
        
        int len = M68K_GetINSNLength(ptr);
        if (len <= 0)
            return 1;
        ptr += len;
    }

    uint16_t opcode = cache_read_16(ICACHE, (uintptr_t)&ptr[0]);
    uint16_t opcode2 = cache_read_16(ICACHE, (uintptr_t)&ptr[1]);

    /* In case of FNOP check subsequent instruction */
    if (opcode == 0xf280 && opcode2 == 0x0000)
    {
        if (level == 5)
            return 1;
        else {
            return FPSR_Update_Needed(ptr + 2, level + 1);
        }
    }

    /*
        If FMOVE to MEM skip this instruction and repeat check.
    */
    if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xe000) == 0x6000) /* FMOVE to MEM */
    {
        ptr += 2 + SR_GetEALength(ptr + 2, opcode & 0x3f, 0);
        return FPSR_Update_Needed(ptr, level + 1);
    }

    /*
        Update FPSR condition codes only if subsequent FPU instruction
        is one of following: FBcc, FDBcc, FMOVEM, FScc, FTRAPcc
    */

    if ((opcode & 0xff80) == 0xf280)    /* FBcc */
        return 1;
    if ((opcode & 0xfff8) == 0xf248 && (opcode2 & 0xffc0) == 0) /* FDBcc */
        return 1;
    if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xc700) == 0xc000) /* FMOVEM */
        return 1;
    if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xc3ff) == 0x8000) /* FMOVEM special */
        return 1;
    if ((opcode & 0xffc0) == 0xf240 && (opcode2 & 0xffc0) == 0) /* FScc */
        return 1;
    if ((opcode & 0xfff8) == 0xf278 && (opcode2 & 0xffc0) == 0) /* FTRAPcc */
        return 1;
    if ((opcode & 0xffc0) == 0xf340) /* FRESTORE */
        return 1;
    if ((opcode & 0xffc0) == 0xf300) /* FSAVE */
        return 1;

    return 0;
}

static const uint8_t IntTable[32] = {
    [1] = 0b1110000,
    [2] = 0b0000000,
    [3] = 0b0001000,
    [4] = 0b0010000,
    [5] = 0b0010100,
    [6] = 0b0011000,
    [7] = 0b0011100,
    [8] = 0b0100000,
    [9] = 0b0100010,
    [10]= 0b0100100,
    [11]= 0b0100110,
    [12]= 0b0101000,
    [13]= 0b0101010,
    [14]= 0b0101100,
    [15]= 0b0101110,
    [16]= 0b0110000,
    [17]= 0b0110001,
    [18]= 0b0110010,
    [19]= 0b0110011,
    [20]= 0b0110100,
    [21]= 0b0110101,
    [22]= 0b0110110,
    [23]= 0b0110111,
    [24]= 0b0111000,
    [25]= 0b0111001,
    [26]= 0b0111010,
    [27]= 0b0111011,
    [28]= 0b0111100,
    [29]= 0b0111101,
    [30]= 0b0111110,
    [31]= 0b0111111,
};

/* Allocates FPU register and fetches data according to the R/M field of the FPU opcode */
void FPU_FetchData(struct TranslatorContext *ctx, uint8_t *reg, uint16_t opcode,
        uint16_t opcode2, uint8_t *ext_count, uint8_t single)
{
    union {
        uint64_t u64;
        uint16_t u16[4];
    } u;

    (void)single;

    /* IF R/M is zero, then source identifier is FPU reg number. */
    if ((opcode2 & 0x4000) == 0)
    {
        *reg = RA_MapFPURegister(ctx, (opcode2 >> 10) & 7);
    }
    else
    {
        /*
            R/M was set to 1, the source is defined by EA stored in first part of the
            opcode. Source identifier specifies the data length.

            Get EA, eventually (in case of mode 000 - Dn) perform simple data transfer.
            Otherwise get address from EA and fetch data here
        */

        /* The regtister was not yet assigned? assign it to a temporary reg now */
        if (*reg == 0xff)
            *reg = RA_AllocFPURegister(ctx);

        uint8_t ea = opcode & 0x3f;
        enum FPUOpSize size = (opcode2 >> 10) & 7;
        int32_t imm_offset = 0;

        /* Case 1: mode 000 - Dn */
        if ((ea & 0x38) == 0)
        {
            uint8_t int_reg = 0xff;

            switch (size)
            {
                /* Single - move to single half of the reg, convert to double */
                case SIZE_S:
                    EMIT_LoadFromEffectiveAddress(ctx, 4, &int_reg, ea, ext_count, 1, NULL);
                    EMIT(ctx, 
                        fmsr(*reg, int_reg),
                        fcvtds(*reg, *reg)
                    );
                    RA_FreeARMRegister(ctx, int_reg);
                    break;

                case SIZE_L:
                    EMIT_LoadFromEffectiveAddress(ctx, 4, &int_reg, ea, ext_count, 1, NULL);
                    EMIT(ctx, scvtf_32toD(*reg, int_reg));
                    RA_FreeARMRegister(ctx, int_reg);
                    break;

                case SIZE_W:
                    EMIT_LoadFromEffectiveAddress(ctx, 0x80 | 2, &int_reg, ea, ext_count, 1, NULL);
                    EMIT(ctx, scvtf_32toD(*reg, int_reg));
                    RA_FreeARMRegister(ctx, int_reg);
                    break;

                case SIZE_B:
                    EMIT_LoadFromEffectiveAddress(ctx, 0x80 | 1, &int_reg, ea, ext_count, 1, NULL);
                    EMIT(ctx, scvtf_32toD(*reg, int_reg));
                    RA_FreeARMRegister(ctx, int_reg);
                    break;

                default:
                    kprintf("[JIT] LineF: wrong argument size %d for Dn access at %08x\n", (int)size, ctx->tc_M68kCodePtr - 1);
            }
        }
        /* Case 2: mode 111:100 - immediate */
        else if (ea == 0x3c)
        {
            /* Fetch data *or* pointer to data into int_reg */
            uint8_t int_reg = 0xff;
            int not_yet_done = 0;

            switch (size)
            {
                case SIZE_S:
                    union {
                        uint32_t i;
                        float f;
                    } u;
                    u.i = (uint32_t)cache_read_32(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);
                    /* Check if immediate constant is possible */
                    if ((u.i & 0x7ffff) == 0 && ((u.i & 0x7e000000) == 0x40000000 || (u.i & 0x7e000000) == 0x3e000000)) {
                        uint8_t imm = (u.i >> 19) & 0x7f;
                        if (u.i & 0x80000000) imm |= 0x80;
                        EMIT(ctx, fmov(*reg, imm));
                    } else {
                        int8_t off = 4;
                        EMIT_GetOffsetPC(ctx, &off);
                        EMIT(ctx, 
                            flds(*reg, REG_PC, off),
                            fcvtds(*reg, *reg)
                        );
                    }
                    *ext_count += 2;
                    break;

                case SIZE_L:
                    int32_t imm32 = (uint32_t)cache_read_32(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);
                    switch (imm32) {
                        case 0:
                            EMIT(ctx, fmov_0(*reg));
                            break;
                        case 1:
                            EMIT(ctx, fmov_1(*reg));
                            break;
                        default:
                            if (_abs(imm32) < 32) {
                                uint8_t sign = imm32 < 0 ? 1 : 0;
                                if (sign) imm32 = -imm32;
                                uint8_t constval = IntTable[imm32] | sign << 7;
                                EMIT(ctx, fmov(*reg, constval));
                            }
                            else {
                                int_reg = RA_AllocARMRegister(ctx);
                                EMIT_LoadImmediate(ctx, int_reg, imm32);
                                EMIT(ctx, scvtf_32toD(*reg, int_reg));
                            }
                    }
                    *ext_count += 2;
                    break;
                
                case SIZE_W:
                    int16_t imm = (int16_t)cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);
                    switch (imm) {
                        case 0:
                            EMIT(ctx, fmov_0(*reg));
                            break;
                        case 1:
                            EMIT(ctx, fmov_1(*reg));
                            break;
                        default:
                            if (_abs(imm) < 32) {
                                uint8_t sign = imm < 0 ? 1 : 0;
                                if (sign) imm = -imm;
                                uint8_t constval = IntTable[imm] | sign << 7;
                                EMIT(ctx, fmov(*reg, constval));
                            }
                            else {
                                int_reg = RA_AllocARMRegister(ctx);
                                EMIT_LoadImmediate(ctx, int_reg, imm);
                                EMIT(ctx, scvtf_32toD(*reg, int_reg));
                            }
                    }
                    *ext_count += 1;
                    break;

                case SIZE_B:
                    int8_t imm8 = (int8_t)cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);
                    switch (imm8) {
                        case 0:
                            EMIT(ctx, fmov_0(*reg));
                            break;
                        case 1:
                            EMIT(ctx, fmov_1(*reg));
                            break;
                        default:
                            if (_abs(imm8) < 32) {
                                uint8_t sign = imm8 < 0 ? 1 : 0;
                                if (sign) imm8 = -imm8;
                                uint8_t constval = IntTable[imm8] | sign << 7;
                                EMIT(ctx, fmov(*reg, constval));
                            }
                            else {
                                int_reg = RA_AllocARMRegister(ctx);
                                EMIT(ctx, 
                                    mov_immed_s8(int_reg, imm8),
                                    scvtf_32toD(*reg, int_reg)
                                );
                            }
                    }
                    *ext_count += 1;
                    break;

                case SIZE_D:
                    union {
                        uint64_t i;
                        double f;
                    } ud;
                    ud.i = (uint64_t)cache_read_64(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);
                    /* Check if immediate constant is possible */
                    if ((ud.i & 0x0000ffffffffffffULL) == 0 && 
                       ((ud.i & 0x7fc0000000000000ULL) == 0x4000000000000000ULL || 
                        (ud.i & 0x7fc0000000000000ULL) == 0x3fc0000000000000ULL)) {
                        uint8_t imm = (ud.i >> 48) & 0x7f;
                        if (ud.i & 0x8000000000000000ULL) imm |= 0x80;
                        EMIT(ctx, fmov(*reg, imm));
                    } else {
                        int8_t off = 4;
                        EMIT_GetOffsetPC(ctx, &off);
                        EMIT(ctx, fldd(*reg, REG_PC, off));
                    }
                    *ext_count += 4;
                    break;

                default:
                    EMIT_LoadFromEffectiveAddress(ctx, 0, &int_reg, ea, ext_count, 0, NULL);
                    not_yet_done = 1;
                    break;
            }

            /* if data not yet in the reg, use the address to load it into FPU register */
            if (not_yet_done)
            {
                switch(size)
                {
                    case SIZE_D:
                        EMIT(ctx, fldd(*reg, int_reg, 0));
                        *ext_count += 4;
                        break;

                    case SIZE_X:
                        get_Load96(ctx);
                        EMIT(ctx, 
                            str64_offset_preindex(31, 30, -16),
                            mov_reg(1, int_reg),
                            blr(reg_Load96),
                            mov_reg_to_simd(*reg, TS_D, 0, 0),
                            ldr64_offset_postindex(31, 30, 16)
                        );
                        *ext_count += 6;
                        break;

                    case SIZE_P:
                        u.u64 = (uintptr_t)PackedToDouble;

                        EMIT_SaveRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 7));

                        EMIT(ctx, 
                            ldr64_offset(int_reg, 0, 0),
                            ldr64_offset(int_reg, 1, 8),
                        
                            mov64_immed_u16(2, u.u16[3], 0),
                            movk64_immed_u16(2, u.u16[2], 1),
                            movk64_immed_u16(2, u.u16[1], 2),
                            movk64_immed_u16(2, u.u16[0], 3),

                            blr(2),

                            fcpyd(*reg, 0)
                        );

                        EMIT_RestoreRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 7));
                        *ext_count += 6;
                        break;

                    default:
                        break;
                }
            }

            RA_FreeARMRegister(ctx, int_reg);
        }
        /* Case 3: get pointer to data (EA) and fetch yourself */
        else
        {
            uint8_t int_reg = 0xff;
            uint8_t val_reg = 0xff;
            uint8_t mode = (opcode & 0x0038) >> 3;
            int8_t pre_sz = 0;
            int8_t post_sz = 0;

            if (mode == 4 || mode == 3)
                EMIT_LoadFromEffectiveAddress(ctx, 0, &int_reg, opcode & 0x3f, ext_count, 0, NULL);
            else
                EMIT_LoadFromEffectiveAddress(ctx, 0, &int_reg, opcode & 0x3f, ext_count, 1, &imm_offset);

            /* Pre index? Adjust base register accordingly */
            if (mode == 4) {
                pre_sz = FPUDataSize[size];

                if ((pre_sz == 1) && ((opcode & 7) == 7))
                    pre_sz = 2;
                
                pre_sz = -pre_sz;
            }
            /* Post index? Adjust base register accordingly */
            else if (mode == 3) {
                post_sz = FPUDataSize[size];

                if ((post_sz == 1) && ((opcode & 7) == 7))
                    post_sz = 2;
            }

            switch (size)
            {
                case SIZE_P:
                    {
                        if (pre_sz)
                        {
                            EMIT(ctx, sub_immed(int_reg, int_reg, -pre_sz));
                        }
                        if (imm_offset < -255 || imm_offset > 251) {
                            uint8_t off = RA_AllocARMRegister(ctx);

                            if (imm_offset > -4096 && imm_offset < 0)
                            {
                                EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                            }
                            else if (imm_offset >= 0 && imm_offset < 4096)
                            {
                                EMIT(ctx, add_immed(off, int_reg, imm_offset));
                            }
                            else
                            {
                                EMIT_LoadImmediate(ctx, off, imm_offset);
                                EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                            }
                            RA_FreeARMRegister(ctx, int_reg);
                            int_reg = off;
                            imm_offset = 0;
                        }

                        u.u64 = (uintptr_t)PackedToDouble;

                        EMIT_SaveRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 7));

                        EMIT(ctx, 
                            ldur64_offset(int_reg, 0, imm_offset),
                            ldur64_offset(int_reg, 1, imm_offset + 8),
                        
                            mov64_immed_u16(2, u.u16[3], 0),
                            movk64_immed_u16(2, u.u16[2], 1),
                            movk64_immed_u16(2, u.u16[1], 2),
                            movk64_immed_u16(2, u.u16[0], 3),

                            blr(2),
                        
                            fcpyd(*reg, 0)
                        );

                        EMIT_RestoreRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 7));

                        if (post_sz)
                        {
                            EMIT(ctx, add_immed(int_reg, int_reg, post_sz));
                        }
                    }
                    break;

                case SIZE_X:
                    {
                        if (pre_sz)
                        {
                            EMIT(ctx, sub_immed(int_reg, int_reg, -pre_sz));
                        }
                        if (imm_offset < -255 || imm_offset > 251) {
                            uint8_t off = RA_AllocARMRegister(ctx);

                            if (imm_offset > -4096 && imm_offset < 0)
                            {
                                EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                            }
                            else if (imm_offset >= 0 && imm_offset < 4096)
                            {
                                EMIT(ctx, add_immed(off, int_reg, imm_offset));
                            }
                            else
                            {
                                EMIT_LoadImmediate(ctx, off, imm_offset);
                                EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                            }
                            RA_FreeARMRegister(ctx, int_reg);
                            int_reg = off;
                            imm_offset = 0;
                        }

                        get_Load96(ctx);
                        EMIT(ctx, str64_offset_preindex(31, 30, -16));
                        if (imm_offset < 0)
                            EMIT(ctx, sub_immed(1, int_reg, -imm_offset));
                        else
                            EMIT(ctx, add_immed(1, int_reg, imm_offset));
                        EMIT(ctx, 
                            blr(reg_Load96),
                            mov_reg_to_simd(*reg, TS_D, 0, 0),
                            ldr64_offset_postindex(31, 30, 16)
                        );

                        //EMIT_Load96bitFP(ctx, *reg, int_reg, imm_offset);

                        if (post_sz)
                        {
                            EMIT(ctx, add_immed(int_reg, int_reg, post_sz));
                        }
                    }
                    break;
                case SIZE_D:
                    {
                        if (pre_sz)
                        {
                            EMIT(ctx, fldd_preindex(*reg, int_reg, pre_sz));
                        }
                        else if (post_sz)
                        {
                            EMIT(ctx, fldd_postindex(*reg, int_reg, post_sz));
                        }
                        else if (imm_offset >= -255 && imm_offset <= 255)
                        {
                            EMIT(ctx, fldd(*reg, int_reg, imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 32760 && !(imm_offset & 7))
                        {
                            EMIT(ctx, fldd_pimm(*reg, int_reg, imm_offset >> 3));
                        }
                        else
                        {
                            uint8_t off = RA_AllocARMRegister(ctx);
                            if (imm_offset > -4096 && imm_offset < 0)
                            {
                                EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                            }
                            else if (imm_offset >= 0 && imm_offset < 4096)
                            {
                                EMIT(ctx, add_immed(off, int_reg, imm_offset));
                            }
                            else
                            {
                                EMIT_LoadImmediate(ctx, off, imm_offset);
                                EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                            }
                            EMIT(ctx, fldd(*reg, off, 0));
                            RA_FreeARMRegister(ctx, off);
                        }
                    }
                    break;
                case SIZE_S:
                    if (pre_sz)
                    {
                        EMIT(ctx, flds_preindex(*reg, int_reg, pre_sz));
                    }
                    else if (post_sz)
                    {
                        EMIT(ctx, flds_postindex(*reg, int_reg, post_sz));
                    }
                    else if (imm_offset >= -255 && imm_offset <= 255)
                    {
                        EMIT(ctx, flds(*reg, int_reg, imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 16380 && !(imm_offset & 3))
                    {
                        EMIT(ctx, flds_pimm(*reg, int_reg, imm_offset >> 2));
                    }
                    else
                    {
                        uint8_t off = RA_AllocARMRegister(ctx);
                        if (imm_offset > -4096 && imm_offset < 0)
                        {
                            EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 4096)
                        {
                            EMIT(ctx, add_immed(off, int_reg, imm_offset));
                        }
                        else
                        {
                            EMIT_LoadImmediate(ctx, off, imm_offset);
                            EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                        }
                        EMIT(ctx, flds(*reg, off, 0));
                        RA_FreeARMRegister(ctx, off);
                    }
                    EMIT(ctx, fcvtds(*reg, *reg));
                    break;
                case SIZE_L:
                    val_reg = RA_AllocARMRegister(ctx);

                    if (pre_sz)
                    {
                        EMIT(ctx, ldr_offset_preindex(int_reg, val_reg, pre_sz));
                    }
                    else if (post_sz)
                    {
                        EMIT(ctx, ldr_offset_postindex(int_reg, val_reg, post_sz));
                    }
                    else if (imm_offset >= -255 && imm_offset <= 255)
                    {
                        EMIT(ctx, ldur_offset(int_reg, val_reg, imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 16380 && !(imm_offset & 3))
                    {
                        EMIT(ctx, ldr_offset(int_reg, val_reg, imm_offset));
                    }
                    else
                    {
                        uint8_t off = RA_AllocARMRegister(ctx);
                        if (imm_offset > -4096 && imm_offset < 0)
                        {
                            EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 4096)
                        {
                            EMIT(ctx, add_immed(off, int_reg, imm_offset));
                        }
                        else
                        {
                            EMIT_LoadImmediate(ctx, off, imm_offset);
                            EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                        }
                        EMIT(ctx, ldr_offset(off, val_reg, 0));
                        RA_FreeARMRegister(ctx, off);
                    }
                    EMIT(ctx, scvtf_32toD(*reg, val_reg));
                    break;
                case SIZE_W:
                    val_reg = RA_AllocARMRegister(ctx);

                    if (pre_sz)
                    {
                        EMIT(ctx, ldrsh_offset_preindex(int_reg, val_reg, pre_sz));
                    }
                    else if (post_sz)
                    {
                        EMIT(ctx, ldrsh_offset_postindex(int_reg, val_reg, post_sz));
                    }
                    else if (imm_offset >= -255 && imm_offset <= 255)
                    {
                        EMIT(ctx, ldursh_offset(int_reg, val_reg, imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 8190 && !(imm_offset & 1))
                    {
                        EMIT(ctx, ldrsh_offset(int_reg, val_reg, imm_offset));
                    }
                    else
                    {
                        uint8_t off = RA_AllocARMRegister(ctx);
                        if (imm_offset > -4096 && imm_offset < 0)
                        {
                            EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 4096)
                        {
                            EMIT(ctx, add_immed(off, int_reg, imm_offset));
                        }
                        else
                        {
                            EMIT_LoadImmediate(ctx, off, imm_offset);
                            EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                        }
                        EMIT(ctx, ldrsh_offset(off, val_reg, 0));
                        RA_FreeARMRegister(ctx, off);
                    }
                    EMIT(ctx, scvtf_32toD(*reg, val_reg));
                    break;
                case SIZE_B:
                    val_reg = RA_AllocARMRegister(ctx);

                    if (pre_sz)
                    {
                        EMIT(ctx, ldrsb_offset_preindex(int_reg, val_reg, pre_sz));
                    }
                    else if (post_sz)
                    {
                        EMIT(ctx, ldrsb_offset_postindex(int_reg, val_reg, post_sz));
                    }
                    else if (imm_offset >= -255 && imm_offset <= 255)
                    {
                        EMIT(ctx, ldursb_offset(int_reg, val_reg, imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, ldrsb_offset(int_reg, val_reg, imm_offset));
                    }
                    else
                    {
                        uint8_t off = RA_AllocARMRegister(ctx);
                        if (imm_offset > -4096 && imm_offset < 0)
                        {
                            EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 4096)
                        {
                            EMIT(ctx, add_immed(off, int_reg, imm_offset));
                        }
                        else
                        {
                            EMIT_LoadImmediate(ctx, off, imm_offset);
                            EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                        }
                        EMIT(ctx, ldrsb_offset(off, val_reg, 0));
                        RA_FreeARMRegister(ctx, off);
                    }
                    EMIT(ctx, scvtf_32toD(*reg, val_reg));
                    break;
                default:
                    break;
            }

            if ((mode == 4) || (mode == 3))
            {
                RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
            }

            RA_FreeARMRegister(ctx, int_reg);
            RA_FreeARMRegister(ctx, val_reg);
        }
    }
}

/* Allocates FPU register and fetches data according to the R/M field of the FPU opcode */
static inline uint32_t round_exact(uint8_t dst, uint8_t src)
{
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    /* FRINTX sets IXC on rounding. The legacy helper emits FRINTI. */
    return I32(0x1e674000 | (dst & 31) | ((src & 31) << 5));
#else
    return frint64x(dst, src);
#endif
}

/* FCVTZS checks the 32-bit range. Detect an additional byte or word
 * overflow before the existing saturating store discards the high bits. */
static inline void narrow_store_status(struct TranslatorContext *ctx, uint8_t value, unsigned width)
{
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    EMIT(ctx, sbfx(0, value, 0, width), eor_reg(0, 0, value, LSL, 0), cbz(0, 4),
         mrs(0, 3, 3, 4, 4, 1), orr_immed(0, 0, 1, 0), msr(0, 3, 3, 4, 4, 1));
#else
    (void)ctx;
    (void)value;
    (void)width;
#endif
}

static uint8_t FPU_StoreData(struct TranslatorContext *ctx, uint8_t reg, uint16_t opcode,
        uint16_t opcode2, uint8_t *ext_count)
{
    /*
        Store is always to memory, R/M was set to 1, the source is FPU register, target is
        defined by EA stored in first part of the opcode. Destination identifier specifies
        the data length.

        Get EA, eventually (in case of mode 000 - Dn) perform simple data transfer.
        Otherwise get address from EA and store data here
    */

    uint8_t ea = opcode & 0x3f;
    enum FPUOpSize size = (opcode2 >> 10) & 7;
    uint8_t post_ea = 0xff;
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    if (size == SIZE_L || size == SIZE_W || size == SIZE_B || size == SIZE_S) {
        EMIT_FlushPC(ctx);
        EMIT(ctx, msr(31, 3, 3, 4, 4, 1));
        post_ea = 31; /* Dn has no memory address */
    }
#endif
    int32_t imm_offset = 0;

    /* Case 1: mode 000 - Dn */
    if ((ea & 0x38) == 0)
    {
        uint8_t int_reg = 0xff;
        uint8_t tmp_reg = 0xff;
        uint8_t tmp_reg_2 = 0xff;
        uint8_t vfp_reg = RA_AllocFPURegister(ctx);

        switch (size)
        {
            case SIZE_S:
                int_reg = RA_MapM68kRegisterForWrite(ctx, ea & 7); // Destination for write only, discard contents
                EMIT(ctx, 
                    fcvtsd(vfp_reg, reg),                  // Convert double to single
                    fmrs(int_reg, vfp_reg)                 // Move single to destination ARM reg
                );
                RA_FreeARMRegister(ctx, int_reg);
                break;

            case SIZE_L:
                int_reg = RA_MapM68kRegisterForWrite(ctx, ea & 7); // Destination for write only, discard contents
                EMIT(ctx, 
                    round_exact(vfp_reg, reg),
                    fcvtzs_Dto32(int_reg, vfp_reg)
                );
                RA_FreeARMRegister(ctx, int_reg);
                break;

            case SIZE_W:
                int_reg = RA_MapM68kRegister(ctx, ea & 7);
                tmp_reg = RA_AllocARMRegister(ctx);
                tmp_reg_2 = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    round_exact(vfp_reg, reg),
                    fcvtzs_Dto32(tmp_reg, vfp_reg));
                narrow_store_status(ctx, tmp_reg, 16);
                EMIT(ctx,
                    /* Saturate the result to match in 16 bits */
                    cmn_immed_lsl12(tmp_reg, 8),
                    movn_immed_u16(tmp_reg_2, 0x7fff, 0),
                    csel(tmp_reg, tmp_reg, tmp_reg_2, A64_CC_GE),
                    mov_immed_u16(tmp_reg_2, 0x7fff, 0),
                    cmp_reg(tmp_reg, tmp_reg_2, LSL, 0),
                    csel(tmp_reg, tmp_reg, tmp_reg_2, A64_CC_LE),
                    bfi(int_reg, tmp_reg, 0, 16)
                );
                RA_SetDirtyM68kRegister(ctx, ea & 7);
                RA_FreeARMRegister(ctx, tmp_reg);
                RA_FreeARMRegister(ctx, tmp_reg_2);
                RA_FreeARMRegister(ctx, int_reg);
                break;

            case SIZE_B:
                int_reg = RA_MapM68kRegister(ctx, ea & 7);
                tmp_reg = RA_AllocARMRegister(ctx);
                tmp_reg_2 = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    round_exact(vfp_reg, reg),
                    fcvtzs_Dto32(tmp_reg, vfp_reg));
                narrow_store_status(ctx, tmp_reg, 8);
                EMIT(ctx,
                    /* Saturate the result to match in 16 bits */
                    cmn_immed(tmp_reg, 128),
                    movn_immed_u16(tmp_reg_2, 0x7f, 0),
                    csel(tmp_reg, tmp_reg, tmp_reg_2, A64_CC_GE),
                    mov_immed_u16(tmp_reg_2, 0x7f, 0),
                    cmp_immed(tmp_reg, 127),
                    csel(tmp_reg, tmp_reg, tmp_reg_2, A64_CC_LE),
                    bfi(int_reg, tmp_reg, 0, 8)
                );
                RA_SetDirtyM68kRegister(ctx, ea & 7);
                RA_FreeARMRegister(ctx, tmp_reg);
                RA_FreeARMRegister(ctx, int_reg);
                RA_FreeARMRegister(ctx, tmp_reg_2);
                break;

            default:
                kprintf("[JIT] LineF: wrong argument size %d for Dn access\n", (int)size);
        }

        RA_FreeFPURegister(ctx, vfp_reg);
    }
    /* Case 2: get pointer to data (EA) and store yourself */
    else
    {
        uint8_t int_reg = 0xff;
        uint8_t val_reg = 0xff;
        uint8_t mode = (opcode & 0x0038) >> 3;
        uint8_t vfp_reg = RA_AllocFPURegister(ctx);
        int8_t pre_sz = 0;
        int8_t post_sz = 0;
        int8_t k = 0;
        uint8_t tmp32 = RA_AllocARMRegister(ctx);
        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        if (mode == 4 || mode == 3)
            EMIT_LoadFromEffectiveAddress(ctx, 0, &int_reg, opcode & 0x3f, ext_count, 0, NULL);
        else
            EMIT_LoadFromEffectiveAddress(ctx, 0, &int_reg, opcode & 0x3f, ext_count, 1, &imm_offset);

        /* Pre index? Adjust base register accordingly */
        if (mode == 4) {
            pre_sz = FPUDataSize[size];

            if ((pre_sz == 1) && ((opcode & 7) == 7))
                pre_sz = 2;
            
            pre_sz = -pre_sz;
        }
        /* Post index? Adjust base register accordingly */
        else if (mode == 3) {
            post_sz = FPUDataSize[size];

            if ((post_sz == 1) && ((opcode & 7) == 7))
                post_sz = 2;
        }

        switch (size)
        {
            case SIZE_P:
                u.u64 = (uintptr_t)DoubleToPacked;
                k = opcode2 & 0x7f;

                if (pre_sz)
                {
                    EMIT(ctx, sub_immed(int_reg, int_reg, -pre_sz));
                }

                if (reg != 0) {
                    EMIT(ctx, fcpyd(0, reg));
                }

                if (imm_offset >= -255 && imm_offset <= 251)
                {
                    EMIT_SaveRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));

                    EMIT(ctx, 
                        mov_reg(19, int_reg),
                        mov_immed_s8(0, k),
                    
                        mov64_immed_u16(1, u.u16[3], 0),
                        movk64_immed_u16(1, u.u16[2], 1),
                        movk64_immed_u16(1, u.u16[1], 2),
                        movk64_immed_u16(1, u.u16[0], 3),

                        blr(1),
                
                        ror64(1, 1, 32),
                        stur64_offset(19, 0, imm_offset),
                        stur_offset(19, 1, imm_offset + 8)
                    );

                    EMIT_RestoreRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));
                }
                else
                {
                    uint8_t off = 19;
                    
                    EMIT_SaveRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));

                    if (imm_offset > -4096 && imm_offset < 0)
                    {
                        EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, add_immed(off, int_reg, imm_offset));
                    }
                    else
                    {
                        EMIT_LoadImmediate(ctx, off, imm_offset);
                        EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                    }

                    EMIT(ctx, 
                        mov_immed_s8(0, k),

                        mov64_immed_u16(1, u.u16[3], 0),
                        movk64_immed_u16(1, u.u16[2], 1),
                        movk64_immed_u16(1, u.u16[1], 2),
                        movk64_immed_u16(1, u.u16[0], 3),

                        blr(1),

                        ror64(1, 1, 32),
                        stur64_offset(19, 0, 0),
                        stur_offset(19, 1, 8)
                    );

                    EMIT_RestoreRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));
                }

                if (post_sz)
                {
                    EMIT(ctx, add_immed(int_reg, int_reg, post_sz));
                }
                break;
            
            case SIZE_Pdyn:
                u.u64 = (uintptr_t)DoubleToPacked;
                k = RA_MapM68kRegister(ctx, (opcode2 >> 4) & 7);

                if (pre_sz)
                {
                    EMIT(ctx, sub_immed(int_reg, int_reg, -pre_sz));
                }

                if (reg != 0) {
                    EMIT(ctx, fcpyd(0, reg));
                }

                if (imm_offset >= -255 && imm_offset <= 251)
                {
                    EMIT_SaveRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));

                    EMIT(ctx, 
                        mov_reg(0, k),
                        mov_reg(19, int_reg),

                        mov64_immed_u16(1, u.u16[3], 0),
                        movk64_immed_u16(1, u.u16[2], 1),
                        movk64_immed_u16(1, u.u16[1], 2),
                        movk64_immed_u16(1, u.u16[0], 3),

                        blr(1),

                        ror64(1, 1, 32),
                        stur64_offset(19, 0, imm_offset),
                        stur_offset(19, 1, imm_offset + 8)
                    );

                    EMIT_RestoreRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));
                }
                else
                {
                    uint8_t off = 19;
                    
                    EMIT_SaveRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));

                    EMIT(ctx, mov_reg(0, k));

                    if (imm_offset > -4096 && imm_offset < 0)
                    {
                        EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, add_immed(off, int_reg, imm_offset));
                    }
                    else
                    {
                        EMIT_LoadImmediate(ctx, off, imm_offset);
                        EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                    }

                    EMIT(ctx, 
                        mov64_immed_u16(1, u.u16[3], 0),
                        movk64_immed_u16(1, u.u16[2], 1),
                        movk64_immed_u16(1, u.u16[1], 2),
                        movk64_immed_u16(1, u.u16[0], 3),

                        blr(1),

                        ror64(1, 1, 32),
                        stur64_offset(19, 0, 0),
                        stur_offset(19, 1, 8)
                    );

                    EMIT_RestoreRegFrame(ctx, (RA_GetTempAllocMask() | REG_PROTECT | 3 | (1 << 19)));
                }

                if (post_sz)
                {
                    EMIT(ctx, add_immed(int_reg, int_reg, post_sz));
                }
                break;

            case SIZE_X:
                {
                    if (pre_sz)
                    {
                        EMIT(ctx, sub_immed(int_reg, int_reg, -pre_sz));
                    }
                    if (imm_offset >= -255 && imm_offset <= 251)
                    {
                        get_Save96(ctx);
                        EMIT(ctx, str64_offset_preindex(31, 30, -16));
                        if (imm_offset < 0)
                            EMIT(ctx, sub_immed(1, int_reg, -imm_offset));
                        else
                            EMIT(ctx, add_immed(1, int_reg, imm_offset));
                        EMIT(ctx, 
                            mov_simd_to_reg(0, reg, TS_D, 0),
                            blr(reg_Save96),
                            ldr64_offset_postindex(31, 30, 16)
                        );

                        //EMIT_Store96bitFP(ctx, reg, int_reg, imm_offset);
                    }
                    else
                    {
                        uint8_t off = RA_AllocARMRegister(ctx);
                        if (imm_offset > -4096 && imm_offset < 0)
                        {
                            EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 4096)
                        {
                            EMIT(ctx, add_immed(off, int_reg, imm_offset));
                        }
                        else
                        {
                            EMIT_LoadImmediate(ctx, off, imm_offset);
                            EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                        }

                        get_Save96(ctx);
                        EMIT(ctx, 
                            str64_offset_preindex(31, 30, -16),
                            mov_reg(1, off),
                            mov_simd_to_reg(0, reg, TS_D, 0),
                            blr(reg_Save96),
                            ldr64_offset_postindex(31, 30, 16)
                        );

                        //EMIT_Store96bitFP(ctx, reg, off, 0);
                        RA_FreeARMRegister(ctx, off);
                    }
                    if (post_sz)
                    {
                        EMIT(ctx, add_immed(int_reg, int_reg, post_sz));
                    }
                }
                break;
            case SIZE_D:
                {
                    if (pre_sz)
                    {
                        EMIT(ctx, fstd_preindex(reg, int_reg, pre_sz));
                    }
                    else if (post_sz)
                    {
                        EMIT(ctx, fstd_postindex(reg, int_reg, post_sz));
                    }
                    else if (imm_offset >= -255 && imm_offset <= 255)
                    {
                        EMIT(ctx, fstd(reg, int_reg, imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 32760 && !(imm_offset & 7))
                    {
                        EMIT(ctx, fstd_pimm(reg, int_reg, imm_offset >> 3));
                    }
                    else
                    {
                        uint8_t off = RA_AllocARMRegister(ctx);
                        if (imm_offset > -4096 && imm_offset < 0)
                        {
                            EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                        }
                        else if (imm_offset >= 0 && imm_offset < 4096)
                        {
                            EMIT(ctx, add_immed(off, int_reg, imm_offset));
                        }
                        else
                        {
                            EMIT_LoadImmediate(ctx, off, imm_offset);
                            EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                        }
                        EMIT(ctx, fstd(reg, off, 0));
                        RA_FreeARMRegister(ctx, off);
                    }
                }
                break;
            case SIZE_S:
                EMIT(ctx, fcvtsd(vfp_reg, reg));
                if (pre_sz)
                {
                    EMIT(ctx, fsts_preindex(vfp_reg, int_reg, pre_sz));
                }
                else if (post_sz)
                {
                    EMIT(ctx, fsts_postindex(vfp_reg, int_reg, post_sz));
                }
                else if (imm_offset >= -255 && imm_offset <= 255)
                {
                    EMIT(ctx, fsts(vfp_reg, int_reg, imm_offset));
                }
                else if (imm_offset >= 0 && imm_offset < 16380 && !(imm_offset & 3))
                {
                    EMIT(ctx, fsts_pimm(vfp_reg, int_reg, imm_offset >> 2));
                }
                else
                {
                    uint8_t off = RA_AllocARMRegister(ctx);
                    if (imm_offset > -4096 && imm_offset < 0)
                    {
                        EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, add_immed(off, int_reg, imm_offset));
                    }
                    else
                    {
                        EMIT_LoadImmediate(ctx, off, imm_offset);
                        EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                    }
                    EMIT(ctx, fsts(vfp_reg, off, 0));
                    RA_FreeARMRegister(ctx, off);
                }
                break;
            case SIZE_L:
                val_reg = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    round_exact(vfp_reg, reg),
                    fcvtzs_Dto32(val_reg, vfp_reg)
                );

                if (pre_sz)
                {
                    EMIT(ctx, str_offset_preindex(int_reg, val_reg, pre_sz));
                }
                else if (post_sz)
                {
                    EMIT(ctx, str_offset_postindex(int_reg, val_reg, post_sz));
                }
                else if (imm_offset >= -255 && imm_offset <= 255)
                {
                    EMIT(ctx, stur_offset(int_reg, val_reg, imm_offset));
                }
                else if (imm_offset >= 0 && imm_offset < 16380 && !(imm_offset & 3))
                {
                    EMIT(ctx, str_offset(int_reg, val_reg, imm_offset));
                }
                else
                {
                    uint8_t off = RA_AllocARMRegister(ctx);
                    if (imm_offset > -4096 && imm_offset < 0)
                    {
                        EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, add_immed(off, int_reg, imm_offset));
                    }
                    else
                    {
                        EMIT_LoadImmediate(ctx, off, imm_offset);
                        EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                    }
                    EMIT(ctx, str_offset(off, val_reg, 0));
                    RA_FreeARMRegister(ctx, off);
                }
                break;
            case SIZE_W:
                val_reg = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    round_exact(vfp_reg, reg),
                    fcvtzs_Dto32(val_reg, vfp_reg));
                narrow_store_status(ctx, val_reg, 16);
                EMIT(ctx,
                
                    /* Saturate the result to match in 16 bits */
                    cmn_immed_lsl12(val_reg, 8),
                    movn_immed_u16(tmp32, 0x7fff, 0),
                    csel(val_reg, val_reg, tmp32, A64_CC_GE),
                    mov_immed_u16(tmp32, 0x7fff, 0),
                    cmp_reg(val_reg, tmp32, LSL, 0),
                    csel(val_reg, val_reg, tmp32, A64_CC_LE)
                );

                if (pre_sz)
                {
                    EMIT(ctx, strh_offset_preindex(int_reg, val_reg, pre_sz));
                }
                else if (post_sz)
                {
                    EMIT(ctx, strh_offset_postindex(int_reg, val_reg, post_sz));
                }
                else if (imm_offset >= -255 && imm_offset <= 255)
                {
                    EMIT(ctx, sturh_offset(int_reg, val_reg, imm_offset));
                }
                else if (imm_offset >= 0 && imm_offset < 8190 && !(imm_offset & 1))
                {
                    EMIT(ctx, strh_offset(int_reg, val_reg, imm_offset));
                }
                else
                {
                    uint8_t off = RA_AllocARMRegister(ctx);
                    if (imm_offset > -4096 && imm_offset < 0)
                    {
                        EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, add_immed(off, int_reg, imm_offset));
                    }
                    else
                    {
                        EMIT_LoadImmediate(ctx, off, imm_offset);
                        EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                    }
                    EMIT(ctx, strh_offset(off, val_reg, 0));
                    RA_FreeARMRegister(ctx, off);
                }
                break;
            case SIZE_B:
                val_reg = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    round_exact(vfp_reg, reg),
                    fcvtzs_Dto32(val_reg, vfp_reg));
                narrow_store_status(ctx, val_reg, 8);
                EMIT(ctx,

                    /* Saturate the result to match in 16 bits */
                    cmn_immed(val_reg, 128),
                    movn_immed_u16(tmp32, 0x7f, 0),
                    csel(val_reg, val_reg, tmp32, A64_CC_GE),
                    mov_immed_u16(tmp32, 0x7f, 0),
                    cmp_immed(val_reg, 127),
                    csel(val_reg, val_reg, tmp32, A64_CC_LE)
                );

                if (pre_sz)
                {
                    EMIT(ctx, strb_offset_preindex(int_reg, val_reg, pre_sz));
                }
                else if (post_sz)
                {
                    EMIT(ctx, strb_offset_postindex(int_reg, val_reg, post_sz));
                }
                else if (imm_offset >= -255 && imm_offset <= 255)
                {
                    EMIT(ctx, sturb_offset(int_reg, val_reg, imm_offset));
                }
                else if (imm_offset >= 0 && imm_offset < 4096)
                {
                    EMIT(ctx, strb_offset(int_reg, val_reg, imm_offset));
                }
                else
                {
                    uint8_t off = RA_AllocARMRegister(ctx);
                    if (imm_offset > -4096 && imm_offset < 0)
                    {
                        EMIT(ctx, sub_immed(off, int_reg, -imm_offset));
                    }
                    else if (imm_offset >= 0 && imm_offset < 4096)
                    {
                        EMIT(ctx, add_immed(off, int_reg, imm_offset));
                    }
                    else
                    {
                        EMIT_LoadImmediate(ctx, off, imm_offset);
                        EMIT(ctx, add_reg(off, int_reg, off, LSL, 0));
                    }
                    EMIT(ctx, strb_offset(off, val_reg, 0));
                    RA_FreeARMRegister(ctx, off);
                }
                break;
            default:
                break;
        }

        if ((mode == 4) || (mode == 3))
        {
            RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
        }

        RA_FreeARMRegister(ctx, tmp32);
        RA_FreeFPURegister(ctx, vfp_reg);
        RA_FreeARMRegister(ctx, val_reg);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        if (post_ea != 0xff) {
            post_ea = RA_AllocARMRegister(ctx);
            EMIT_LoadImmediate(ctx, post_ea, (uint32_t)imm_offset - post_sz);
            EMIT(ctx, add_reg(post_ea, int_reg, post_ea, LSL, 0));
        }
#endif
        RA_FreeARMRegister(ctx, int_reg);
    }
    return post_ea;
}

void clear_entire_dcache(void);
/* Clean and invalidate entire data cache, code after ARMv8 architecture reference manual */
void  __attribute__((used)) __clear_entire_dcache(void)
{
    __asm__ volatile(
"       .globl clear_entire_dcache      \n"
"clear_entire_dcache:                   \n"
"       stp     x0, x1, [sp, #-112]!    \n"
"       stp     x2, x3, [sp, #16]       \n"
"       stp     x4, x5, [sp, #2*16]     \n"
"       stp     x7, x8, [sp, #3*16]     \n"
"       stp     x9, x10, [sp, #4*16]    \n"
"       stp     x11, x16, [sp, #5*16]   \n"
"       str     x17, [sp, #6*16]        \n"
"       mrs     x0, CLIDR_EL1           \n"
"       and     w3, w0, #0x07000000     \n" // Get 2 x Level of Coherence
"       lsr     w3, w3, #23             \n"
"       cbz     w3, 5f                  \n"
"       mov     w10, #0                 \n" // W10 = 2 x cache level
"       mov     w8, #1                  \n" // W8 = constant 0b1
"1:     add     w2, w10, w10, lsr #1    \n" // Calculate 3 x cache level
"       lsr     w1, w0, w2              \n" // extract 3-bit cache type for this level
"       and     w1, w1, #0x7            \n"
"       cmp     w1, #2                  \n"
"       b.lt    4f                      \n" // No data or unified cache at this level
"       msr     CSSELR_EL1, x10         \n" // Select this cache level
"       isb                             \n" // Synchronize change of CSSELR
"       mrs     x1, CCSIDR_EL1          \n" // Read CCSIDR
"       and     w2, w1, #7              \n" // W2 = log2(linelen)-4
"       add     w2, w2, #4              \n" // W2 = log2(linelen)
"       ubfx    w4, w1, #3, #10         \n" // W4 = max way number, right aligned
"       clz     w5, w4                  \n" // W5 = 32-log2(ways), bit position of way in DC operand
"       lsl     w9, w4, w5              \n" // W9 = max way number, aligned to position in DC operand
"       lsl     w16, w8, w5             \n" // W16 = amount to decrement way number per iteration
"2:     ubfx    w7, w1, #13, #15        \n" // W7 = max set number, right aligned
"       lsl     w7, w7, w2              \n" // W7 = max set number, aligned to position in DC operand
"       lsl     w17, w8, w2             \n" // W17 = amount to decrement set number per iteration
"3:     orr     w11, w10, w9            \n" // W11 = combine way number and cache number ...
"       orr     w11, w11, w7            \n" // ... and set number for DC operand
"       dc      CISW, x11               \n" // Do data cache clean and invalidate by set and way
"       subs    w7, w7, w17             \n" // Decrement set number
"       b.ge    3b                      \n"
"       subs    x9, x9, x16             \n" // Decrement way number
"       b.ge    2b                      \n"
"4:     add     w10, w10, #2            \n" // Increment 2 x cache level
"       cmp     w3, w10                 \n"
"       dsb     sy                      \n" // Ensure completion of previous cache maintenance instruction
"       b.gt    1b                      \n"
"5:                                     \n"
"       ldp     x2, x3, [sp, #16]       \n"
"       ldp     x4, x5, [sp, #2*16]     \n"
"       ldp     x7, x8, [sp, #3*16]     \n"
"       ldp     x9, x10, [sp, #4*16]    \n"
"       ldp     x11, x16, [sp, #5*16]   \n"
"       ldr     x17, [sp, #6*16]        \n"
"       ldp     x0, x1, [sp], #112      \n"
"       ret                             \n"
"       .ltorg                          \n"
    );
}

void invalidate_entire_dcache(void);
/* Invalidate entire data cache, code after ARMv8 architecture reference manual */
void __attribute__((used)) __invalidate_entire_dcache(void)
{
    __asm__ volatile(
"       .globl  invalidate_entire_dcache\n"
"invalidate_entire_dcache:              \n"
"       stp     x0, x1, [sp, #-112]!    \n"
"       stp     x2, x3, [sp, #16]       \n"
"       stp     x4, x5, [sp, #2*16]     \n"
"       stp     x7, x8, [sp, #3*16]     \n"
"       stp     x9, x10, [sp, #4*16]    \n"
"       stp     x11, x16, [sp, #5*16]   \n"
"       str     x17, [sp, #6*16]        \n"
"       mrs     x0, CLIDR_EL1           \n"
"       and     w3, w0, #0x07000000     \n" // Get 2 x Level of Coherence
"       lsr     w3, w3, #23             \n"
"       cbz     w3, 5f                  \n"
"       mov     w10, #0                 \n" // W10 = 2 x cache level
"       mov     w8, #1                  \n" // W8 = constant 0b1
"1:     add     w2, w10, w10, lsr #1    \n" // Calculate 3 x cache level
"       lsr     w1, w0, w2              \n" // extract 3-bit cache type for this level
"       and     w1, w1, #0x7            \n"
"       cmp     w1, #2                  \n"
"       b.lt    4f                      \n" // No data or unified cache at this level
"       msr     CSSELR_EL1, x10         \n" // Select this cache level
"       isb                             \n" // Synchronize change of CSSELR
"       mrs     x1, CCSIDR_EL1          \n" // Read CCSIDR
"       and     w2, w1, #7              \n" // W2 = log2(linelen)-4
"       add     w2, w2, #4              \n" // W2 = log2(linelen)
"       ubfx    w4, w1, #3, #10         \n" // W4 = max way number, right aligned
"       clz     w5, w4                  \n" // W5 = 32-log2(ways), bit position of way in DC operand
"       lsl     w9, w4, w5              \n" // W9 = max way number, aligned to position in DC operand
"       lsl     w16, w8, w5             \n" // W16 = amount to decrement way number per iteration
"2:     ubfx    w7, w1, #13, #15        \n" // W7 = max set number, right aligned
"       lsl     w7, w7, w2              \n" // W7 = max set number, aligned to position in DC operand
"       lsl     w17, w8, w2             \n" // W17 = amount to decrement set number per iteration
"3:     orr     w11, w10, w9            \n" // W11 = combine way number and cache number ...
"       orr     w11, w11, w7            \n" // ... and set number for DC operand
"       dc      ISW, x11                \n" // Do data cache invalidate by set and way
"       subs    w7, w7, w17             \n" // Decrement set number
"       b.ge    3b                      \n"
"       subs    x9, x9, x16             \n" // Decrement way number
"       b.ge    2b                      \n"
"4:     add     w10, w10, #2            \n" // Increment 2 x cache level
"       cmp     w3, w10                 \n"
"       dsb     sy                      \n" // Ensure completion of previous cache maintenance instruction
"       b.gt    1b                      \n"
"5:                                     \n"
"       ldp     x2, x3, [sp, #16]       \n"
"       ldp     x4, x5, [sp, #2*16]     \n"
"       ldp     x7, x8, [sp, #3*16]     \n"
"       ldp     x9, x10, [sp, #4*16]    \n"
"       ldp     x11, x16, [sp, #5*16]   \n"
"       ldr     x17, [sp, #6*16]        \n"
"       ldp     x0, x1, [sp], #112      \n"
"       ret                             \n"
"       .ltorg                          \n"
    );
}


void __clear_cache(void *begin, void *end);

#define MAX_EPILOGUE_LENGTH 256
uint32_t icache_epilogue[MAX_EPILOGUE_LENGTH];
uint32_t EPOCH;

void *invalidate_instruction_cache(uintptr_t target_addr, uint16_t *pc, uint32_t *arm_pc)
{
    (void)target_addr;
    (void)pc;
    
    int i;
    //uint16_t opcode = cache_read_16(ICACHE, (uintptr_t)&pc[0]);
    //struct M68KTranslationUnit *u;
    //struct Node *n, *next;
    //extern struct List LRU;
    extern void *jit_tlsf;
    //extern struct M68KState *__m68k_state;

    (void)jit_tlsf;

    //kprintf("[LINEF] ICache flush... Opcode=%04x, Target=%08x, PC=%08x, ARM PC=%p\n", opcode, target_addr, pc, arm_pc);
    // kprintf("[LINEF] ARM insn: %08x\n", *arm_pc);

    // Invalidate entire instruction cache
    // FIXME: Could be more precise (but most of the time everything is probably flushed anyway)
    // NOT: cache_invalidate_range does not handle length of >16 bytes
    cache_invalidate_all(ICACHE);

    for (i=0; i < MAX_EPILOGUE_LENGTH; i++)
    {
        if (arm_pc[i] == 0xffffffff)
            break;

        icache_epilogue[i] = arm_pc[i];
    }

    //kprintf("[LINEF] Copied %d instructions of epilogue\n", i);
    __clear_cache(&icache_epilogue[0], &icache_epilogue[i]);

    __asm__ volatile("mov "CTX_LAST_PC_ASM",%w0": :"r"(0xffffffff));

    LRU_InvalidateAll();

    EPOCH++;

#if 0
    /* Get the scope */
    switch (opcode & 0x18) {
        case 0x08:  /* Line */
            // kprintf("[LINEF] Invalidating line\n");
            ForeachNodeSafe(&LRU, n, next)
            {
                u = (struct M68KTranslationUnit *)((intptr_t)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));

                // If highest address of unit is lower than the begin flushed area, or lowest address of unit higher than the flushed area end
                // then skip the unit
                if ((uintptr_t)u->mt_M68kLow > ((target_addr + 16) & ~15) || (uintptr_t)u->mt_M68kHigh < (target_addr & ~15))
                    continue;

                if (__m68k_state->JIT_CONTROL & JCCF_SOFT)
                {
                    // Weak cflush. Generate invalid entry address instead of flushing. Fault handler will
                    // verify block checksum and eventually discard it
                    uintptr_t e = (uintptr_t)u->mt_ARMEntryPoint;
                    e &= 0x00ffffffffffffffULL;
                    e |= 0xaa00000000000000ULL;
                    u->mt_ARMEntryPoint = (void*)e;
                }
                else
                {
                    // kprintf("[LINEF] Unit %p, %08x-%08x match! Removing.\n", u, u->mt_M68kLow, u->mt_M68kHigh);
                    REMOVE(&u->mt_LRUNode);
                    REMOVE(&u->mt_HashNode);
                    tlsf_free(jit_tlsf, u);

                    __m68k_state->JIT_UNIT_COUNT--;
                    __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
                }
            }
            break;
        case 0x10:  /* Page */
            // kprintf("[LINEF] Invalidating page\n");
            ForeachNodeSafe(&LRU, n, next)
            {
                u = (struct M68KTranslationUnit *)((intptr_t)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));

                // If highest address of unit is lower than the begin flushed area, or lowest address of unit higher than the flushed area end
                // then skip the unit
                if ((uintptr_t)u->mt_M68kLow > ((target_addr + 4096) & ~4095) || (uintptr_t)u->mt_M68kHigh < (target_addr & ~4095))
                    continue;

                // kprintf("[LINEF] Unit %p, %08x-%08x match! Removing.\n", u, u->mt_M68kLow, u->mt_M68kHigh);

                if (__m68k_state->JIT_CONTROL & JCCF_SOFT)
                {
                    // Weak cflush. Generate invalid entry address instead of flushing. Fault handler will
                    // verify block checksum and eventually discard it
                    uintptr_t e = (uintptr_t)u->mt_ARMEntryPoint;
                    e &= 0x00ffffffffffffffULL;
                    e |= 0xaa00000000000000ULL;
                    u->mt_ARMEntryPoint = (void*)e;
                }
                else
                {
                    REMOVE(&u->mt_LRUNode);
                    REMOVE(&u->mt_HashNode);
                    tlsf_free(jit_tlsf, u);

                    __m68k_state->JIT_UNIT_COUNT--;
                    __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
                }
            }
            break;
        case 0x18:  /* All */
            // kprintf("[LINEF] Invalidating all\n");            
            if (__m68k_state->JIT_CONTROL & JCCF_SOFT)
            {
                if (__m68k_state->JIT_UNIT_COUNT < __m68k_state->JIT_SOFTFLUSH_THRESH)
                {
                    ForeachNode(&LRU, n)
                    {
                        uintptr_t uptr = ((uintptr_t)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
                        uptr += __builtin_offsetof(struct M68KTranslationUnit, mt_ARMEntryPoint);

                        // Weak cflush. Generate invalid entry address instead of flushing. Fault handler will
                        // verify block checksum and eventually discard it
                        *(uint8_t *)uptr = 0xaa;
                    }
                }
                else
                {
                    while (
#if EMU68_WEAK_CFLUSH_SLOW
                            __m68k_state->JIT_UNIT_COUNT >= __m68k_state->JIT_SOFTFLUSH_THRESH &&
#endif
                            (n = REMHEAD(&LRU)))
                    {
                        u = (struct M68KTranslationUnit *)((intptr_t)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
             
                        REMOVE(&u->mt_HashNode);
                        tlsf_free(jit_tlsf, u);
                        
                        __m68k_state->JIT_UNIT_COUNT--;
                    }
                    __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
#if EMU68_WEAK_CFLUSH_SLOW
                    ForeachNode(&LRU, n)
                    {
                        uintptr_t uptr = ((uintptr_t)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
                        uptr += __builtin_offsetof(struct M68KTranslationUnit, mt_ARMEntryPoint);

                        // Weak cflush. Generate invalid entry address instead of flushing. Fault handler will
                        // verify block checksum and eventually discard it
                        *(uint8_t *)uptr = 0xaa;
                    }
#endif
                }
            }
            else
            {
                while ((n = REMHEAD(&LRU))) {
                    u = (struct M68KTranslationUnit *)((intptr_t)n - __builtin_offsetof(struct M68KTranslationUnit, mt_LRUNode));
                    // kprintf("[LINEF] Removing unit %p\n", u);                
                    REMOVE(&u->mt_HashNode);
                    tlsf_free(jit_tlsf, u);
                }
                __m68k_state->JIT_UNIT_COUNT = 0;
                __m68k_state->JIT_CACHE_FREE = tlsf_get_free_size(jit_tlsf);
            }
            break;
    }
#endif

    return &icache_epilogue[0];
}

void trampoline_icache_invalidate(void);
void __attribute__((used)) __trampoline_icache_invalidate(void)
{
    __asm__ volatile(".globl trampoline_icache_invalidate\ntrampoline_icache_invalidate: bl invalidate_instruction_cache\n\tbr x0");
}

uint32_t EMIT_FPU(struct TranslatorContext *ctx)
{
    uint16_t opcode = cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[0]);
    uint16_t opcode2 = cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);
    uint8_t ext_count = 1;
    uint32_t insn_consumed = 1;
    
    ctx->tc_M68kCodePtr++;

    /* FMOVECR reg */
    if (opcode == 0xf200 && (opcode2 & 0xfc00) == 0x5c00)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOVECR\n");
            shown = 1;
        }

        union {
            double d;
            uint64_t u64;
            uint16_t u16[4];
        } u;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t offset = opcode2 & 0x7f;

        /* Alloc destination FP register for write */
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        /*
            Load pointer to constants into base register, then load the value from table into
            destination VFP register, finally skip the base address (which is not an ARM INSN)
        */
        if (offset == C_10P0) {
            EMIT(ctx, fmov_1(fp_dst));
        }
        else if (offset == C_ZERO) {
            EMIT(ctx, fmov_0(fp_dst));
        }
        else {
            u.u64 = (uintptr_t)constants;
            EMIT(ctx, 
                mov64_immed_u16(0, u.u16[3], 0),
                movk64_immed_u16(0, u.u16[2], 1),
                movk64_immed_u16(0, u.u16[1], 2),
                movk64_immed_u16(0, u.u16[0], 3),
                fldd_pimm(fp_dst, 0, offset)
            );
        }
        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            if (offset == C_ZERO)
            {
                EMIT(ctx, 
                    bic_immed(fpsr, fpsr, 4, 32 - FPSRB_NAN),
                    orr_immed(fpsr, fpsr, 1, 32 - FPSRB_Z)
                );
            }
            else if (offset < C_ZERO || offset >= C_LN2)
            {
                EMIT(ctx, bic_immed(fpsr, fpsr, 4, 32 - FPSRB_NAN));
            }
            else
            {
                EMIT(ctx, fcmpzd(fp_dst));
                EMIT_GetFPUFlags(ctx, fpsr);
            }
        }
    }
    /* FABS */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0018 || (opcode2 & 0xa07b) == 0x0058))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FABS\n");
            shown = 1;
        }

        val_FPIAR = (uintptr_t)&ctx->tc_M68kCodePtr[-1];

        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        /* ARM sign operations alone never raise invalid on a signalling NaN. */
        EMIT(ctx, fcmpzd(fp_src));
#endif
        EMIT(ctx, fabsd(fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 1, 0xff);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FADD */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0022 || (opcode2 & 0xa07b) == 0x0062))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FADD\n");
            shown = 1;
        }

        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, faddd(fp_dst, fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 0, 0xff);

        RA_SetDirtyFPURegister(ctx, fp_dst);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
#ifdef CM5_68060
            arithmetic_class(ctx, fpsr, fp_dst);
#endif
        }
    }
    /* AArch64 B.NV is unconditional. Never emit it for FBF/FBSF. */
    else if ((opcode & 0xffaf) == 0xf280)
    {
        if (opcode & 0x40) ++ext_count;
        static int shown = 0;
        if (!shown) {
            kprintf("FNOP\n");
            shown = 1;
        }
        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
        EMIT_FlushPC(ctx);
    }
    /* FBcc */
    else if ((opcode & 0xff80) == 0xf280)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FBcc\n");
            shown = 1;
        }

        uint8_t fpsr = RA_GetFPSR(ctx);
        uint8_t predicate = opcode & 0x3f;
        bool compared=false;
#if defined(CM5_060_HYBRID) && defined(CM5_STRICT_FP)
        /* FCMP left NZCV live and proved both operands ordered. Require
         * adjacency in both streams, including any inserted callbacks. */
        compared=ctx->tc_FPBatch.compare_end==ctx->tc_CodePtr &&
                 ctx->tc_FPBatch.compare_next==ctx->tc_M68kCodePtr-1;
#endif
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        if (!compared && (predicate & 0x30) == 0x10)
            check_bsun(ctx);
#endif
        uint8_t success_condition = 0;
        uint8_t tmp_cc = 0xff;
        uint32_t *tmpptr;

        /* Test predicate with masked signalling bit, operations are the same */
        switch (predicate & 0x0f)
        {
            case F_CC_EQ: /* Z == 0 */
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_EQ;
                }
                else
                {
                    EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)));
                    success_condition = A64_CC_NE;
                }
                break;
            case F_CC_NE: /* Z == 1 */
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_NE;
                }
                else
                {
                    EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)));
                    success_condition = A64_CC_EQ;
                }
                break;
            case F_CC_OGT: /* NAN == 0 && Z == 0 && N == 0 */
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = ARM_CC_GT;
                }
                else
                {
                    tmp_cc = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_N | FPSR_NAN) >> 16, 1),
                        tst_reg(fpsr, tmp_cc, LSL, 0)
                    );
                    success_condition = ARM_CC_EQ;
                }
                break;
            case F_CC_ULE: /* NAN == 1 || Z == 1 || N == 1 */
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_N | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = ARM_CC_NE;
                break;
            case F_CC_OGE: // Z == 1 || (N == 0 && NAN == 0)
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_GE;
                }
                else
                {
                    tmp_cc = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)),
                        b_cc(A64_CC_NE, 4),
                        orr_reg(tmp_cc, fpsr, fpsr, LSL, 3), // N | NAN -> N (== 0 only if N=0 && NAN=0)
                        eor_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_N)), // !N -> N
                        tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_N))
                    );
                    success_condition = A64_CC_NE;
                }
                break;
            case F_CC_ULT: // NAN == 1 || (N == 1 && Z == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)),
                    b_cc(A64_CC_NE, 4),
                    eor_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_Z)), // Invert Z
                    and_reg(tmp_cc, tmp_cc, tmp_cc, LSL, 1), // !Z & N -> N
                    tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_N))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OLT: // N == 1 && (NAN == 0 && Z == 0)
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_LT;
                }
                else
                {
                    tmp_cc = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        bic_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_I)),
                        orr_reg(tmp_cc, tmp_cc, tmp_cc, LSL, 2), // NAN | Z -> Z
                        eor_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_N)), // Invert N
                        tst_immed(tmp_cc, 2, 31 & (32 - FPSRB_Z)) // Test N==0 && Z == 0
                    );
                    success_condition = A64_CC_EQ;
                }
                break;
            case F_CC_UGE: // NAN == 1 || (Z == 1 || N == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    eor_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_N)),
                    bic_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_I)),
                    tst_immed(tmp_cc, 4, 31 & (32 - FPSRB_NAN))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OLE: // Z == 1 || (N == 1 && NAN == 0)
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_LE;
                }
                else
                {
                    tmp_cc = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)),
                        b_cc(A64_CC_NE, 4),
                        eor_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_NAN)), // Invert NAN
                        and_reg(tmp_cc, tmp_cc, tmp_cc, LSL, 3),   // !NAN & N -> N
                        tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_N))
                    );
                    success_condition = A64_CC_NE;
                }
                break;
            case F_CC_UGT: // NAN == 1 || (N == 0 && Z == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)),
                    b_cc(A64_CC_NE, 4),
                    orr_reg(tmp_cc, fpsr, fpsr, LSR, 1),
                    mvn_reg(tmp_cc, tmp_cc, LSL, 0), //eor_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_Z));
                    tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_Z))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OGL:
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = A64_CC_EQ;
                break;
            case F_CC_UEQ:
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OR:
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_VC;
                }
                else
                {
                    EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)));
                    success_condition = A64_CC_EQ;
                }
                break;
            case F_CC_UN:
                if (compared || host_flags == FP_FLAGS)
                {
                    success_condition = A64_CC_VS;
                }
                else
                {
                    EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)));
                    success_condition = A64_CC_NE;
                }
                break;
            case F_CC_F:    // This is NOP - handled one "if" before
                success_condition = A64_CC_NV;
                break;
            case F_CC_T:    // Unconditional branch to target
                success_condition = A64_CC_AL;
                break;
        }
        RA_FreeARMRegister(ctx, tmp_cc);

        int8_t local_pc_off = 2;

        EMIT_GetOffsetPC(ctx, &local_pc_off);
        EMIT_ResetOffsetPC(ctx);

        //uint8_t reg = RA_AllocARMRegister(ctx);

        intptr_t branch_target = (intptr_t)(ctx->tc_M68kCodePtr);
        intptr_t branch_offset = 0;

        /* use 16-bit offset */
        if ((opcode & 0x0040) == 0x0000)
        {
            branch_offset = (int16_t)cache_read_16(ICACHE, (uintptr_t)ctx->tc_M68kCodePtr++);
        }
        /* use 32-bit offset */
        else
        {
            uint16_t lo16, hi16;
            hi16 = cache_read_16(ICACHE, (uintptr_t)ctx->tc_M68kCodePtr++);
            lo16 = cache_read_16(ICACHE, (uintptr_t)ctx->tc_M68kCodePtr++);
            branch_offset = lo16 | (hi16 << 16);
        }

        branch_offset += local_pc_off;

        int take_branch = 0;

#if EMU68_DEF_BRANCH_AUTO
        /* Branch backward with distance up to EMU68_DEF_BRANCH_AUTO_RANGE bytes considered as taken */
        if(branch_offset - local_pc_off < 0)
            take_branch = 1;
        else
            take_branch = 0;
#else
#if EMU68_DEF_BRANCH_TAKEN
        take_branch = 1;
#else
        take_branch = 0;
#endif
#endif

        if (take_branch)
        {
            success_condition ^= 1;
        }

        /* Prepare fake jump on condition, assume def branch is taken */
        uint32_t fixup_type = FIXUP_BCC;
        EMIT(ctx, b_cc(success_condition, 1));
        tmpptr = ctx->tc_CodePtr - 1;

        branch_target += branch_offset - local_pc_off;

        /* Insert the branch non-taken case here */
        if (!take_branch)
        {
            intptr_t local_pc_off_16 = local_pc_off - 2;

            /* Adjust PC accordingly */
            if ((opcode & 0x0040) == 0x0000)
            {
                local_pc_off_16 += 4;
            }
            /* use 32-bit offset */
            else
            {
                local_pc_off_16 += 6;
            }

            if (local_pc_off_16 > 0 && local_pc_off_16 < 255)
                EMIT(ctx, add_immed(REG_PC, REG_PC, local_pc_off_16));
            else if (local_pc_off_16 > -256 && local_pc_off_16 < 0)
                EMIT(ctx, sub_immed(REG_PC, REG_PC, -local_pc_off_16));
            else if (local_pc_off_16 != 0) {
                EMIT_LoadImmediate(ctx, 0, local_pc_off_16);
                EMIT(ctx, add_reg(REG_PC, REG_PC, 0, LSL, 0));
            }
        }
        else
        {
            if (branch_offset > 0 && branch_offset < 4096)
                EMIT(ctx, add_immed(REG_PC, REG_PC, branch_offset));
            else if (branch_offset > -4096 && branch_offset < 0)
                EMIT(ctx, sub_immed(REG_PC, REG_PC, -branch_offset));
            else if (branch_offset != 0) {
                EMIT_LoadImmediate(ctx, 0, branch_offset);
                EMIT(ctx, add_reg(REG_PC, REG_PC, 0, LSL, 0));
            }

            ctx->tc_M68kCodePtr = (uint16_t *)branch_target;
        }

        /* Now insert the branch taken case - this will be treated as exit code */
        uint32_t *exit_code_start = ctx->tc_CodePtr;

        /* Insert the first case here */
        if (take_branch)
        {
            intptr_t local_pc_off_16 = local_pc_off - 2;

            /* Adjust PC accordingly */
            if ((opcode & 0x0040) == 0x0000)
            {
                local_pc_off_16 += 4;
            }
            /* use 32-bit offset */
            else
            {
                local_pc_off_16 += 6;
            }

            if (local_pc_off_16 > 0 && local_pc_off_16 < 255)
                EMIT(ctx, add_immed(REG_PC, REG_PC, local_pc_off_16));
            else if (local_pc_off_16 > -256 && local_pc_off_16 < 0)
                EMIT(ctx, sub_immed(REG_PC, REG_PC, -local_pc_off_16));
            else if (local_pc_off_16 != 0)
            {
                EMIT_LoadImmediate(ctx, 0, local_pc_off_16);
                EMIT(ctx, add_reg(REG_PC, REG_PC, 0, LSL, 0));
            }
        }
        else
        {
            if (branch_offset > 0 && branch_offset < 4096)
                EMIT(ctx, add_immed(REG_PC, REG_PC, branch_offset));
            else if (branch_offset > -4096 && branch_offset < 0)
                EMIT(ctx, sub_immed(REG_PC, REG_PC, -branch_offset));
            else if (branch_offset != 0)
            {
                EMIT_LoadImmediate(ctx, 0, branch_offset);
                EMIT(ctx, add_reg(REG_PC, REG_PC, 0, LSL, 0));
            }
        }
        /* Insert local exit */
        EMIT_ChainExit(ctx, 1);
        uint32_t *exit_code_end = ctx->tc_CodePtr;

        /* Insert fixup location */
        EMIT(ctx, 
            exit_code_end - tmpptr,
            fixup_type,
            exit_code_end - exit_code_start,
            INSN_TO_LE(MARKER_EXIT_BLOCK)
        );
        
        #if 0

        uint8_t pc_yes = RA_AllocARMRegister(ctx);
        uint8_t pc_no = RA_AllocARMRegister(ctx);

        if (branch_offset > 0 && branch_offset < 4096)
            EMIT(ctx, add_immed(pc_yes, REG_PC, branch_offset));
        else if (branch_offset > -4096 && branch_offset < 0)
            EMIT(ctx, sub_immed(pc_yes, REG_PC, -branch_offset));
        else if (branch_offset != 0) {
            EMIT(ctx, movw_immed_u16(reg, branch_offset));
            if ((branch_offset >> 16) & 0xffff)
                EMIT(ctx, movt_immed_u16(reg, (branch_offset >> 16) & 0xffff));
            EMIT(ctx, add_reg(pc_yes, REG_PC, reg, LSL, 0));
        }
        else { EMIT(ctx, mov_reg(pc_yes, REG_PC)); }

        branch_target += branch_offset - local_pc_off;

        int16_t local_pc_off_16 = local_pc_off - 2;

        /* Adjust PC accordingly */
        if ((opcode & 0x0040) == 0x0000)
        {
            local_pc_off_16 += 4;
        }
        /* use 32-bit offset */
        else
        {
            local_pc_off_16 += 6;
        }

        if (local_pc_off_16 > 0 && local_pc_off_16 < 255)
            EMIT(ctx, add_immed(pc_no, REG_PC, local_pc_off_16));
        else if (local_pc_off_16 > -256 && local_pc_off_16 < 0)
            EMIT(ctx, sub_immed(pc_no, REG_PC, -local_pc_off_16));
        else if (local_pc_off_16 != 0) {
            EMIT(ctx, movw_immed_u16(reg, local_pc_off_16));
            if ((local_pc_off_16 >> 16) & 0xffff)
                EMIT(ctx, movt_immed_u16(reg, local_pc_off_16 >> 16));
            EMIT(ctx, add_reg(pc_no, REG_PC, reg, LSL, 0));
        }
        EMIT(ctx, csel(REG_PC, pc_yes, pc_no, success_condition));
        RA_FreeARMRegister(ctx, pc_yes);
        RA_FreeARMRegister(ctx, pc_no);
        tmpptr = ctx->tc_CodePtr;
#if EMU68_DEF_BRANCH_AUTO
        if(
            branch_target < (intptr_t)ctx->tc_M68kCodePtr /*&&
            ((intptr_t)ctx->tc_M68kCodePtr - branch_target) < EMU68_DEF_BRANCH_AUTO_RANGE  */
        )
            EMIT(ctx, b_cc(success_condition, 1));
        else
            EMIT(ctx, b_cc(success_condition^1, 1));
#else
#if EMU68_DEF_BRANCH_TAKEN
        EMIT(ctx, b_cc(success_condition, 1));
#else
        EMIT(ctx, b_cc(success_condition^1, 1));
#endif
#endif

#if EMU68_DEF_BRANCH_AUTO
        if(
            branch_target < (intptr_t)ctx->tc_M68kCodePtr /*&&
            ((intptr_t)ctx->tc_M68kCodePtr - branch_target) < EMU68_DEF_BRANCH_AUTO_RANGE*/
        )
            ctx->tc_M68kCodePtr = (uint16_t *)branch_target;
#else
#if EMU68_DEF_BRANCH_TAKEN
        cx->tc_M68kCodePtr = (uint16_t *)branch_target;
#endif
#endif
        RA_FreeARMRegister(ctx, reg);
        EMIT(ctx, 
            (uint32_t)(uintptr_t)tmpptr,
            1,
            branch_target,
            INSN_TO_LE(0xfffffffe)
        );
        #endif
    }
    /* FDBcc */
    else if ((opcode & 0xfff8) == 0xf248 && (opcode2 & 0xffc0) == 0)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FDBcc\n");
            shown = 1;
        }
        
        /* Extract predicate ignoring signalling flags*/
        uint8_t predicate = opcode2 & 0x0f;

        ctx->tc_M68kCodePtr += ext_count;

        /* Seldom case of FDBT which does nothing */
        if (predicate == F_CC_T)
        {
            /* Emu68 needs to emit at least one aarch64 opcode, push nop */
            EMIT(ctx, nop());
            EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        }
        else
        {
            uint16_t *bra_rel_ptr = ctx->tc_M68kCodePtr - 2;
            uint8_t counter_reg = RA_MapM68kRegister(ctx, opcode & 7);
            uint32_t *branch_1 = NULL;
            uint32_t *branch_2 = NULL;
            uint32_t branch_1_type = 0;
            uint32_t branch_2_type = 0;
            int8_t off8 = 0;
            int32_t off = 6;
            int32_t branch_offset = 4 + (int16_t)cache_read_16(ICACHE, (uintptr_t)ctx->tc_M68kCodePtr++);

            EMIT_GetOffsetPC(ctx, &off8);
            off += off8;
            EMIT_ResetOffsetPC(ctx);

            int32_t true_pc_addend = off;

            off = branch_offset + off8;

            int32_t false_pc_addend = off;

            /* If condition was not false check the condition and eventually break the loop */
            if (predicate != F_CC_F)
            {
                //arm_condition = EMIT_TestCondition(&ptr, m68k_condition);

                ///* Adjust PC, negated CC is loop condition, CC is loop break condition */
                //*ptr++ = csel(REG_PC, c_true, c_false, arm_condition);

                /* conditionally exit loop */
                EMIT_JumpOnFPUCondition(ctx, predicate, 0, &branch_1_type);
                branch_1 = ctx->tc_CodePtr - 1;
            }


            /* Copy register to temporary, shift 16 bits left */
            uint8_t reg = RA_AllocARMRegister(ctx);

            EMIT(ctx, 
                /* Extract counter to 32-bit */
                uxth(reg, counter_reg),
                
                /* Substract 0x10000 from temporary, compare with 0xffff0000 */
                subs_immed(reg, reg, 1)
            );

            RA_SetDirtyM68kRegister(ctx, opcode & 7);

            /* Insert register back */
            EMIT(ctx, bfi(counter_reg, reg, 0, 16));

            branch_2 = ctx->tc_CodePtr;
            branch_2_type = FIXUP_BCC;
            EMIT(ctx, b_cc(A64_CC_MI, 0));
            
            RA_FreeARMRegister(ctx, reg);

            off = false_pc_addend;
            if (off > -4096 && off < 0)
            {
                EMIT(ctx, sub_immed(REG_PC, REG_PC, -off));
            }
            else if (off > 0 && off < 4096)
            {
                EMIT(ctx, add_immed(REG_PC, REG_PC, off));
            }
            else if (off != 0)
            {
                uint8_t reg = RA_AllocARMRegister(ctx);
                EMIT_LoadImmediate(ctx, reg, off);
                EMIT(ctx, 
                    add_reg(REG_PC, REG_PC, reg, LSL, 0)
                );
                RA_FreeARMRegister(ctx, reg);
            }

            ctx->tc_M68kCodePtr = (void *)((uintptr_t)bra_rel_ptr + branch_offset);

            uint32_t *exit_code_start = ctx->tc_CodePtr;

            EMIT(ctx, add_immed(REG_PC, REG_PC, true_pc_addend));

            /* Insert local exit */
            EMIT_ChainExit(ctx, 1);
            uint32_t *exit_code_end = ctx->tc_CodePtr;

            /* Insert fixup location - if branch_1 is not NULL, insert double exit, otherwise single one */
            if (branch_1) {
                /* Insert fixup location */
                EMIT(ctx, 
                    exit_code_end - branch_1,
                    branch_1_type,
                    exit_code_end - branch_2,
                    branch_2_type,
                    exit_code_end - exit_code_start,
                    INSN_TO_LE(MARKER_DOUBLE_EXIT)
                );
            }
            else {
                EMIT(ctx, 
                    exit_code_end - branch_2,
                    branch_2_type,
                    exit_code_end - exit_code_start,
                    INSN_TO_LE(MARKER_EXIT_BLOCK)
                );
            }

            RA_FreeARMRegister(ctx, counter_reg);

            /* Branch backwards further than the code start pointer, break here and in next run auto-aligh the start */
            if (ctx->tc_M68kCodeStart > ctx->tc_M68kCodePtr)
            {
                EMIT(ctx, INSN_TO_LE(MARKER_BREAK));
            }
        }
    }
    /* FCMP */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0038)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FCMP\n");
            shown = 1;
        }

        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, fcmpd(fp_dst, fp_src));
        finish_arithmetic(ctx, 8, fp_dst, fp_src, old, 2 * (ext_count + 1), 0, 0xff);
        /* A returning helper may have changed NZCV. */
#endif
        EMIT(ctx, fcmpd(fp_dst, fp_src));

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FDIV */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0020 || (opcode2 & 0xa07b) == 0x0060))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FDIV\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, fdivd(fp_dst, fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 0, 0xff);

        RA_SetDirtyFPURegister(ctx, fp_dst);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
#ifdef CM5_68060
            arithmetic_class(ctx, fpsr, fp_dst);
#endif
        }
    }
    /* FSGLDIV */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0024))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSGLDIV\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

        EMIT(ctx, 
            fdivd(fp_dst, fp_dst, fp_src),
            fcvtsd(fp_dst, fp_dst),
            fcvtds(fp_dst, fp_dst)
        );

        RA_SetDirtyFPURegister(ctx, fp_dst);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FSINCOS */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa078) == 0x0030))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSINCOS\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst_sin = (opcode2 >> 7) & 7;
        uint8_t fp_dst_cos = opcode2 & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst_sin = RA_MapFPURegisterForWrite(ctx, fp_dst_sin);
        fp_dst_cos = RA_MapFPURegisterForWrite(ctx, fp_dst_cos);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)sincos;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst_cos, 1),
            fcpyd(fp_dst_sin, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst_sin));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FINT */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0001)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FINT\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, round_exact(fp_dst, fp_src));
        finish_arithmetic(ctx, 8, fp_dst, fp_src, old, 2 * (ext_count + 1), 1, 0xff);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FGETEXP */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x001e)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FGETEXP\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t tmp = RA_AllocARMRegister(ctx);

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        EMIT(ctx, 
            mov_simd_to_reg(tmp, fp_src, TS_D, 0),
            ror64(tmp, tmp, 52),
            and_immed(tmp, tmp, 11, 0),
            sub_immed(tmp, tmp, 0x3ff),
            scvtf_32toD(fp_dst, tmp)
        );

        RA_FreeFPURegister(ctx, fp_src);
        RA_FreeARMRegister(ctx, tmp);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FGETMAN */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x001f)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FGETMAN\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t tmp = RA_AllocARMRegister(ctx);

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        EMIT(ctx, 
            mov_simd_to_reg(tmp, fp_src, TS_D, 0),
            bic64_immed(tmp, tmp, 11, 12, 1),
            orr64_immed(tmp, tmp, 10, 12, 1),
            mov_reg_to_simd(fp_dst, TS_D, 0, tmp)
        );

        RA_FreeFPURegister(ctx, fp_src);
        RA_FreeARMRegister(ctx, tmp);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FINTRZ */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0003)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FINTRZ\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        /* FRINTZ truncates silently. FRINTX detects any discarded fraction. */
        EMIT(ctx, round_exact(0, fp_src));
#endif
        EMIT(ctx, frint64z(fp_dst, fp_src));
        finish_arithmetic(ctx, 8, fp_dst, fp_src, old, 2 * (ext_count + 1), 1, 0xff);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FSCALE */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0026)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSCALE\n");
            shown = 1;
        }
        uint8_t int_src = 0xff;
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        switch ((opcode2 >> 10) & 7)
        {
            case 0:
                fp_src = RA_AllocFPURegister(ctx);
                EMIT_LoadFromEffectiveAddress(ctx, 4, &int_src, opcode & 0x3f, &ext_count, 0, NULL);
                break;
            case 4:
                fp_src = RA_AllocFPURegister(ctx);
                EMIT_LoadFromEffectiveAddress(ctx, 0x80 | 2, &int_src, opcode & 0x3f, &ext_count, 0, NULL);
                break;
            case 6:
                fp_src = RA_AllocFPURegister(ctx);
                EMIT_LoadFromEffectiveAddress(ctx, 0x80 | 1, &int_src, opcode & 0x3f, &ext_count, 0, NULL);
                break;
            default:
                int_src = RA_AllocARMRegister(ctx);
                FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
                EMIT(ctx, fcvtzs_Dto32(int_src, fp_src));
                break;
        }
      
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        EMIT(ctx, 
            add_immed(int_src, int_src, 0x3ff),
            lsl64(int_src, int_src, 52),
            bic64_immed(int_src, int_src, 1, 1, 1),
            mov_reg_to_simd(fp_src, TS_D, 0, int_src),
            fmuld(fp_dst, fp_dst, fp_src)
        );

        RA_FreeARMRegister(ctx, int_src);
        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FLOGN */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0014)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FLOGN\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)log;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FREM */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0025)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FREM\n");
            shown = 1;
        }

        uint8_t fp_src = 1;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        EMIT(ctx, fcpyd(0, fp_dst));

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)remquo;

        if (fp_src != 1) {
            EMIT(ctx, fcpyd(1, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            // Clear V0
            fmov_0(0),
            // The result of remquo is not in FPU regiser, but rather integer. Put it into destination now
            mov_reg_to_simd(fp_dst, TS_D, 0, 0),
            // Put quotient byte to the v0 first, before restoring register frame
            mov_reg_to_simd(0, TS_B, 2, 1)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        uint8_t fpsr = RA_ModifyFPSR(ctx);
        EMIT(ctx, bic_immed(fpsr, fpsr, 8, 16));

        // Once frame is resotred, get quotient byte and put it into FPSR
        uint8_t tmp_quot = RA_AllocARMRegister(ctx);
        EMIT(ctx, 
            mov_simd_to_reg(tmp_quot, 0, TS_S, 0),
            orr_reg(fpsr, fpsr, tmp_quot, LSL, 0)
        );
        RA_FreeARMRegister(ctx, tmp_quot);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0021)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOD\n");
            shown = 1;
        }

        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t tmp = RA_AllocARMRegister(ctx);

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        EMIT(ctx, 
            /* Compute FPn / Source */
            fdivd(0, fp_dst, fp_src),
            /* Round to zero the result -> N */
            frint64z(0, 0),
            /* And store for later */
            fcvtzs_Dto64(tmp, 0),
            /* Get Source * N */
            fmuld(1, 0, fp_src),
            /* Calculate reminder */
            fsubd(fp_dst, fp_dst, 1),
            /* Test sign of result */
            fcmpzd(0),
            bic_immed(1, 0, 25, 25),
            orr_immed(0, 0, 25, 25),
            csel(0, 1, 0, A64_CC_PL)
        );

        uint8_t fpsr = RA_ModifyFPSR(ctx);
        EMIT(ctx, bfi(fpsr, 0, 16, 8));

        RA_FreeFPURegister(ctx, fp_src);
        RA_FreeARMRegister(ctx, tmp);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FLOGNP1 */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0006)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FLOGNP1\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)log1p;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FLOG10 */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0015)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FLOG10\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)log10;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FLOG2 */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0016)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FLOG2\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)log2;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FETOX */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0010)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FETOX\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)exp;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FETOXM1 */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0008)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FETOXM1\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)expm1;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FSINH */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0002)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSINH\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)sinh;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FCOSH */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0019)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FCOSH\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)cosh;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FATAN */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x000a)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FATAN\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)atan;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FATANH */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x000d)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FATANH\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)atanh;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FACOS */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x001c)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FACOS\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)acos;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FASIN */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x000c)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FASIN\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)asin;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FTAN */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x000f)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FATAN\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)tan;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FTANH */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0009)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FTANH\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)tanh;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FTENTOX */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0012)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FTENTOX\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)exp10;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);
        
        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FTWOTOX */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x0011)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FTWOTOX\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)exp2;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FMOVE to REG */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0000 || (opcode2 & 0xa07b) == 0x0040))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOVE to REG\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);
        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, fcmpzd(fp_src), fcpyd(fp_dst, fp_src));
        finish_arithmetic(ctx, precision == 4 ? 4 : 8, fp_dst, fp_src, old,
                          2 * (ext_count + 1), 1, 0xff);
#else
        (void)precision;

        if ((opcode2 & 0x4000) == 0)
        {
            fp_src = RA_MapFPURegister(ctx, (opcode2 >> 10) & 7);
            fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);
            EMIT(ctx, fcpyd(fp_dst, fp_src));
        }
        else
        {
            fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);
            FPU_FetchData(ctx, &fp_dst, opcode, opcode2, &ext_count, 0);
        }

        if (precision == 4)
        {
            // FSMOVE (Needed by e.g. https://www.pouet.net/prod.php?which=74668)
            EMIT(ctx, 
                fcvtsd(fp_dst, fp_dst),
                fcvtds(fp_dst, fp_dst)
            );
        }

#endif
        RA_FreeFPURegister(ctx, fp_src);
        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FMOVE to MEM */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xe07f) == 0x6000 || (opcode2 & 0xfc00) == 0x6c00 || (opcode2 & 0xfc0f) == 0x7c00))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOVE to MEM\n");
            shown = 1;
        }
        uint8_t fp_src = (opcode2 >> 7) & 7;
        fp_src = RA_MapFPURegister(ctx, fp_src);
        uint8_t post_ea = FPU_StoreData(ctx, fp_src, opcode, opcode2, &ext_count);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        if (post_ea != 0xff) {
            ctx->tc_FPBatch.eligible = 0;
            RA_ModifyCC(ctx);
            finish_arithmetic(ctx, 8, fp_src, fp_src, fp_src, 2 * (ext_count + 1), 1, post_ea);
            RA_FreeARMRegister(ctx, post_ea);
        }
#else
        (void)post_ea;
#endif

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
    }
    /* FMOVE from special */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xe3ff) == 0xa000)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOVE from SPECIAL\n");
            shown = 1;
        }
        uint8_t reg = 0xff;
        uint8_t dst = 0xff;

        // Handle move to Dn
        if ((opcode & 0x38) == 0 && (opcode2 & 0x1c00) != 0x0400)
        {
            uint8_t dst = RA_MapM68kRegisterForWrite(ctx, opcode & 7);

            switch (opcode2 & 0x1c00)
            {
                case 0x1000:    /* FPCR */
                    reg = RA_GetFPCR(ctx);
                    EMIT(ctx, mov_reg(dst, reg));
                    reg = 0xff;
                    break;
                case 0x0800:    /* FPSR */
                    reg = RA_GetFPSR(ctx);
                    EMIT(ctx, mov_reg(dst, reg));
                    reg = 0xff;
                    break;
            }
        }
        // FPIAR supports both Dn and An direct.
        else if ((opcode & 0x30) == 0)
        {
            uint8_t dst = RA_MapM68kRegisterForWrite(ctx, opcode & 15);

            switch (opcode2 & 0x1c00)
            {
                case 0x0400:    /* FPIAR */
                    if (val_FPIAR != 0xffffffff) {
                        EMIT_LoadImmediate(ctx, dst, val_FPIAR);
                    }
                    else {
                        EMIT(ctx, mov_simd_to_reg(dst, REG_FPIAR));
                    }
                    break;
            }
        }
        // Handle all other cases
        else
        {
            int regnum = 0;
            int offset = 0;

            if ((opcode & 0x38) == 0x20 || (opcode & 0x38) == 0x18) {
                EMIT_LoadFromEffectiveAddress(ctx, 0, &dst, opcode & 0x3f, &ext_count, 0, NULL);
                RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
            }
            else
                EMIT_LoadFromEffectiveAddress(ctx, 0, &dst, opcode & 0x3f, &ext_count, 1, NULL);

            if (opcode2 & 0x0400) regnum++;
            if (opcode2 & 0x0800) regnum++;
            if (opcode2 & 0x1000) regnum++;

            // In predecrement mode reserve whole space first
            if ((opcode & 0x38) == 0x20)
            {
                EMIT(ctx, sub_immed(dst, dst, 4 * regnum));
            }

            if (opcode2 & 0x1000)
            {
                reg = RA_GetFPCR(ctx);
                
                EMIT(ctx, str_offset(dst, reg, offset));
                offset += 4;
            }

            if (opcode2 & 0x0800)
            {
                reg = RA_GetFPSR(ctx);
                EMIT(ctx, str_offset(dst, reg, offset));
                offset += 4;
            }

            if (opcode2 & 0x0400)
            {
                reg = RA_AllocARMRegister(ctx);
                if (val_FPIAR != 0xffffffff) {
                    EMIT_LoadImmediate(ctx, reg, val_FPIAR);
                }
                else {
                    EMIT(ctx, mov_simd_to_reg(reg, REG_FPIAR));
                }
                EMIT(ctx, str_offset(dst, reg, offset));
                RA_FreeARMRegister(ctx, reg);
                reg = 0xff;
            }

            // In postincrement mode adjust the value now
            if ((opcode & 0x38) == 0x18)
            {
                EMIT(ctx, add_immed(dst, dst, 4 * regnum));
            }

            RA_FreeARMRegister(ctx, dst);
        }

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
    }
    /* FMOVE to special */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xe3ff) == 0x8000)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOVE to SPECIAL\n");
            shown = 1;
        }
        uint8_t src = 0xff;
        uint8_t tmp = 0xff;
        uint8_t reg = 0xff;

        // Handle move from Dn
        if ((opcode & 0x38) == 0 && (opcode2 & 0x1c00) != 0x0400)
        {
            EMIT_LoadFromEffectiveAddress(ctx, 4, &src, opcode & 0x3f, &ext_count, 1, NULL);
            switch (opcode2 & 0x1c00)
            {
                case 0x1000:    /* FPCR */
                    tmp = RA_AllocARMRegister(ctx);
                    reg = RA_ModifyFPCR(ctx);
                    EMIT(ctx, mov_reg(reg, src));
                    {
                        uint8_t round = RA_AllocARMRegister(ctx);

                        EMIT(ctx, 
                            get_fpcr(tmp),
                            ubfx(round, reg, 4, 2),
                            neg_reg(round, round, LSL, 0),
                            add_immed(round, round, 4),
                            bfi(tmp, round, 22, 2),
                            set_fpcr(tmp)
                        );

                        RA_FreeARMRegister(ctx, round);
                    }
                    break;
                case 0x0800:    /* FPSR */
                    reg = RA_ModifyFPSR(ctx);
                    EMIT(ctx, mov_reg(reg, src));
                    break;
            }
        }
        // FPIAR supports both Dn and An direct.
        else if ((opcode & 0x30) == 0)
        {
            EMIT_LoadFromEffectiveAddress(ctx, 4, &src, opcode & 0x3f, &ext_count, 1, NULL);
            switch (opcode2 & 0x1c00)
            {
                case 0x0400:    /* FPIAR */
                    val_FPIAR = 0xffffffff;
                    EMIT(ctx, mov_reg_to_simd(REG_FPIAR, src));
                    break;
            }
        }
        // Handle all other cases
        else
        {
            tmp = RA_AllocARMRegister(ctx);
            int regnum = 0;
            int offset = 0;

            if ((opcode & 0x38) == 0x20 || (opcode & 0x38) == 0x18) {
                EMIT_LoadFromEffectiveAddress(ctx, 0, &src, opcode & 0x3f, &ext_count, 0, NULL);
                RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
            }
            else
                EMIT_LoadFromEffectiveAddress(ctx, 0, &src, opcode & 0x3f, &ext_count, 1, NULL);

            if (opcode2 & 0x0400) regnum++;
            if (opcode2 & 0x0800) regnum++;
            if (opcode2 & 0x1000) regnum++;

            /* For immediate mode advance the ext_count accordingly */
            if ((opcode & 0x3f) == 0x3c)
            {
                ext_count += 2*regnum;
            }

            // In predecrement mode reserve whole space first
            if ((opcode & 0x38) == 0x20)
            {
                EMIT(ctx, sub_immed(src, src, 4 * regnum));
            }

            if (opcode2 & 0x1000)
            {
                uint8_t round = RA_AllocARMRegister(ctx);
                reg = RA_ModifyFPCR(ctx);
                
                EMIT(ctx, 
                    ldr_offset(src, tmp, offset),
                    mov_reg(reg, tmp),

                    get_fpcr(tmp),
                    ubfx(round, reg, 4, 2),
                    neg_reg(round, round, LSL, 0),
                    add_immed(round, round, 4),
                    bfi(tmp, round, 22, 2),
                    set_fpcr(tmp)
                );

                RA_FreeARMRegister(ctx, round);

                offset += 4;
            }

            if (opcode2 & 0x0800)
            {
                reg = RA_ModifyFPSR(ctx);
                EMIT(ctx, 
                    ldr_offset(src, tmp, offset),
                    mov_reg(reg, tmp)
                );
                offset += 4;
            }

            if (opcode2 & 0x0400)
            {
                val_FPIAR = 0xffffffff;
                EMIT(ctx, 
                    ldr_offset(src, tmp, offset),
                    mov_reg_to_simd(REG_FPIAR, tmp)
                );
            }

            // In postincrement mode adjust the value now
            if ((opcode & 0x38) == 0x18)
            {
                EMIT(ctx, add_immed(src, src, 4 * regnum));
            }
        }

        RA_FreeARMRegister(ctx, src);
        RA_FreeARMRegister(ctx, tmp);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
    }
    /* FMOVEM */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xc700) == 0xc000)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMOVEM\n");
            shown = 1;
        }
        char dir = (opcode2 >> 13) & 1;
        uint8_t base_reg = 0xff;

        if (dir) { /* FPn to memory */
            uint8_t mode = (opcode & 0x0038) >> 3;

            if (mode == 4 || mode == 3)
                EMIT_LoadFromEffectiveAddress(ctx, 0, &base_reg, opcode & 0x3f, &ext_count, 0, NULL);
            else
                EMIT_LoadFromEffectiveAddress(ctx, 0, &base_reg, opcode & 0x3f, &ext_count, 1, NULL);

            /* Pre index? Note - dynamic mode not supported yet! using double mode instead of extended! */
            if (mode == 4) {
                
                int size = 0;
                int cnt = 0;
                for (int i=0; i < 8; i++)
                    if ((opcode2 & (1 << i)))
                        size++;
                EMIT(ctx, sub_immed(base_reg, base_reg, 12*size));

                get_Save96(ctx);
                EMIT(ctx, str64_offset_preindex(31, 30, -16));

                for (int i=0; i < 8; i++) {
                    if ((opcode2 & (1 << i)) != 0) {
                        uint8_t fp_reg = RA_MapFPURegister(ctx, i);
                        //EMIT(ctx, sub_immed(base_reg, base_reg, 12);

                        EMIT(ctx, 
                            add_immed(1, base_reg, 12*cnt),
                            mov_simd_to_reg(0, fp_reg, TS_D, 0),
                            blr(reg_Save96)
                        );
                        //ptr = EMIT_Store96bitFP(ctx, fp_reg, base_reg, 12*cnt++);
                        //EMIT(ctx, fstd(fp_reg, base_reg, 12*cnt++);

                        cnt++;
                        RA_FreeFPURegister(ctx, fp_reg);
                    }
                }
                EMIT(ctx, ldr64_offset_postindex(31, 30, 16));
                RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
            } else if (mode == 3) {
                kprintf("[JIT] Unsupported FMOVEM operation (REG to MEM postindex)\n");
            } else {
                get_Save96(ctx);
                EMIT(ctx, str64_offset_preindex(31, 30, -16));

                int cnt = 0;
                for (int i=0; i < 8; i++) {
                    if ((opcode2 & (0x80 >> i)) != 0) {
                        uint8_t fp_reg = RA_MapFPURegister(ctx, i);

                        EMIT(ctx, 
                            add_immed(1, base_reg, 12*cnt),
                            mov_simd_to_reg(0, fp_reg, TS_D, 0),
                            blr(reg_Save96)
                        );

                        //ptr = EMIT_Store96bitFP(ctx, fp_reg, base_reg, 12*cnt);
                        //EMIT(ctx, fstd(fp_reg, base_reg, cnt*12);
                        cnt++;
                        RA_FreeFPURegister(ctx, fp_reg);
                    }
                }

                EMIT(ctx, ldr64_offset_postindex(31, 30, 16));
            }
        } else { /* memory to FPn */
            uint8_t mode = (opcode & 0x0038) >> 3;

            if (mode == 4 || mode == 3)
                EMIT_LoadFromEffectiveAddress(ctx, 0, &base_reg, opcode & 0x3f, &ext_count, 0, NULL);
            else
                EMIT_LoadFromEffectiveAddress(ctx, 0, &base_reg, opcode & 0x3f, &ext_count, 1, NULL);

            /* Post index? Note - dynamic mode not supported yet! using double mode instead of extended! */
            if (mode == 3) {
                get_Load96(ctx);
                EMIT(ctx, str64_offset_preindex(31, 30, -16));

                int cnt = 0;
                for (int i=0; i < 8; i++) {
                    if ((opcode2 & (0x80 >> i)) != 0) {
                        uint8_t fp_reg = RA_MapFPURegisterForWrite(ctx, i);

                        EMIT(ctx, 
                            add_immed(1, base_reg, 12*cnt),
                            blr(reg_Load96),
                            mov_reg_to_simd(fp_reg, TS_D, 0, 0)
                        );

                        //ptr = EMIT_Load96bitFP(ctx, fp_reg, base_reg, 12*cnt++);
                        //EMIT(ctx, fldd(fp_reg, base_reg, 12*cnt++);
                        //EMIT(ctx, add_immed(base_reg, base_reg, 12);
                        RA_FreeFPURegister(ctx, fp_reg);
                        cnt++;
                    }
                }

                EMIT(ctx, 
                    ldr64_offset_postindex(31, 30, 16),
                    add_immed(base_reg, base_reg, 12*cnt)
                );
                RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
            } else if (mode == 4) {
                kprintf("[JIT] Unsupported FMOVEM operation (REG to MEM preindex)\n");
            } else {
                get_Load96(ctx);
                EMIT(ctx, str64_offset_preindex(31, 30, -16));

                int cnt = 0;
                for (int i=0; i < 8; i++) {
                    if ((opcode2 & (0x80 >> i)) != 0) {
                        uint8_t fp_reg = RA_MapFPURegisterForWrite(ctx, i);

                        EMIT(ctx, 
                            add_immed(1, base_reg, 12*cnt),
                            blr(reg_Load96),
                            mov_reg_to_simd(fp_reg, TS_D, 0, 0)
                        );
                        //ptr = EMIT_Load96bitFP(ctx, fp_reg, base_reg, 12*cnt);
                        //EMIT(ctx, fldd(fp_reg, base_reg, cnt*12);
                        cnt++;
                        RA_FreeFPURegister(ctx, fp_reg);
                    }
                }

                EMIT(ctx, ldr64_offset_postindex(31, 30, 16));
            }
        }

        RA_FreeARMRegister(ctx, base_reg);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
    }
    /* FMUL */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0023 || (opcode2 & 0xa07b) == 0x0063))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FMUL\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, fmuld(fp_dst, fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 0, 0xff);

        RA_SetDirtyFPURegister(ctx, fp_dst);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
#ifdef CM5_68060
            arithmetic_class(ctx, fpsr, fp_dst);
#endif
        }
    }
    /* FSGLMUL */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0027))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSGLMUL\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

        EMIT(ctx, 
            fmuld(fp_dst, fp_dst, fp_src),
            fcvtsd(fp_dst, fp_dst),
            fcvtds(fp_dst, fp_dst)
        );

        RA_SetDirtyFPURegister(ctx, fp_dst);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FNEG */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x001a || (opcode2 & 0xa07b) == 0x005a))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FNEG\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        /* ARM sign operations alone never raise invalid on a signalling NaN. */
        EMIT(ctx, fcmpzd(fp_src));
#endif
        EMIT(ctx, fnegd(fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 1, 0xff);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /* FTST */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x003a)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FTST\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);

#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_src);
        EMIT(ctx, fcmpzd(fp_src));
        finish_arithmetic(ctx, 8, fp_src, fp_src, old, 2 * (ext_count + 1), 1, 0xff);
        /* A returning helper may have changed NZCV. */
#endif
        EMIT(ctx, fcmpzd(fp_src));

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);
            EMIT_GetFPUFlags(ctx, fpsr);
        }
    }
    /*
        FTRAPcc. Its encoding is FScc with the EA field 111:010/011/100, which is not a valid
        FScc destination, so it has to be caught before the FScc case below.
    */
    else if ((opcode & 0xfff8) == 0xf278 && (opcode & 7) >= 2 && (opcode & 7) <= 4 && (opcode2 & 0xffc0) == 0)
    {
        uint32_t source = (uint32_t)(uintptr_t)(ctx->tc_M68kCodePtr - 1);
        uint8_t predicate = opcode2 & 0x3f;

        /* Skip the optional operand: one word for .W, two words for .L */
        if ((opcode & 7) == 2)
            ext_count += 1;
        else if ((opcode & 7) == 3)
            ext_count += 2;

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
        EMIT_FlushPC(ctx);

        /* If condition is TRUE, always generate exception */
        if ((predicate & 0x0f) == F_CC_T)
        {
            EMIT_Exception(ctx, VECTOR_TRAPcc, 2, source);
            EMIT(ctx, INSN_TO_LE(0xffffffff));
        }
        /* If condition is FALSE, never generate exception, otherwise test FPSR */
        else if ((predicate & 0x0f) != F_CC_F)
        {
            uint32_t *tmpptr;
            uint8_t success_condition = EMIT_TestFPUCondition(ctx, predicate);

            tmpptr = ctx->tc_CodePtr++;
            EMIT_Exception(ctx, VECTOR_TRAPcc, 2, source);
            *tmpptr = b_cc(success_condition ^ 1, ctx->tc_CodePtr - tmpptr);
            EMIT(ctx,
                (uint32_t)(uintptr_t)tmpptr,
                1, 0,
                INSN_TO_LE(0xfffffffe)
            );
        }
    }
    /* FScc */
    else if ((opcode & 0xffc0) == 0xf240 && (opcode2 & 0xffc0) == 0)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FScc\n");
            shown = 1;
        }
        uint8_t fpsr = RA_GetFPSR(ctx);
        uint8_t predicate = opcode2 & 0x3f;
        uint8_t success_condition = 0;
        uint8_t tmp_cc = 0xff;

        /* Test predicate with masked signalling bit, operations are the same */
        switch (predicate & 0x0f)
        {
            case F_CC_EQ:
                EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)));
                success_condition = A64_CC_NE;
                break;
            case F_CC_NE:
                EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)));
                success_condition = A64_CC_EQ;
                break;
            case F_CC_OGT:
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_N | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = ARM_CC_EQ;
                break;
            case F_CC_ULE:
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_N | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = ARM_CC_NE;
                break;
            case F_CC_OGE: // Z == 1 || (N == 0 && NAN == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)),
                    b_cc(A64_CC_NE, 4),
                    orr_reg(tmp_cc, fpsr, fpsr, LSL, 3), // N | NAN -> N (== 0 only if N=0 && NAN=0)
                    eor_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_N)), // !N -> N
                    tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_N))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_ULT: // NAN == 1 || (N == 1 && Z == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)),
                    b_cc(A64_CC_NE, 4),
                    eor_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_Z)), // Invert Z
                    and_reg(tmp_cc, fpsr, tmp_cc, LSL, 1), // !Z & N -> N
                    tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_N))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OLT: // N == 1 && (NAN == 0 && Z == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    bic_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_I)),
                    orr_reg(tmp_cc, tmp_cc, tmp_cc, LSL, 2), // NAN | Z -> Z
                    eor_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_N)), // Invert N
                    tst_immed(tmp_cc, 2, 31 & (32 - FPSRB_Z))  // Test N==0 && Z == 0
                );
                success_condition = A64_CC_EQ;
                break;
            case F_CC_UGE: // NAN == 1 || (Z == 1 || N == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    eor_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_N)),
                    bic_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_I)),
                    tst_immed(tmp_cc, 4, 31 & (32 - FPSRB_NAN))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OLE: // Z == 1 || (N == 1 && NAN == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    tst_immed(fpsr, 1, 31 & (32 - FPSRB_Z)),
                    b_cc(A64_CC_NE, 4),
                    eor_immed(tmp_cc, fpsr, 1, 31 & (32 - FPSRB_NAN)), // Invert NAN
                    and_reg(tmp_cc, tmp_cc, tmp_cc, LSL, 3),   // !NAN & N -> N
                    tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_N))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_UGT: // NAN == 1 || (N == 0 && Z == 0)
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)),
                    b_cc(A64_CC_NE, 4),
                    orr_reg(tmp_cc, fpsr, fpsr, LSR, 1),
                    eor_immed(tmp_cc, tmp_cc, 1, 31 & (32 - FPSRB_Z)),
                    tst_immed(tmp_cc, 1, 31 & (32 - FPSRB_Z))
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OGL:
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = A64_CC_EQ;
                break;
            case F_CC_UEQ:
                tmp_cc = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    mov_immed_u16(tmp_cc, (FPSR_Z | FPSR_NAN) >> 16, 1),
                    tst_reg(fpsr, tmp_cc, LSL, 0)
                );
                success_condition = A64_CC_NE;
                break;
            case F_CC_OR:
                EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)));
                success_condition = A64_CC_EQ;
                break;
            case F_CC_UN:
                EMIT(ctx, tst_immed(fpsr, 1, 31 & (32 - FPSRB_NAN)));
                success_condition = A64_CC_NE;
                break;
        }
        RA_FreeARMRegister(ctx, tmp_cc);

        if ((opcode & 0x38) == 0)
        {
            /* FScc Dx case */
            uint8_t dest = RA_MapM68kRegister(ctx, opcode & 7);
            RA_SetDirtyM68kRegister(ctx, opcode & 7);

            if ((predicate & 0x0f) == F_CC_F)
            {
                EMIT(ctx, bic_immed(dest, dest, 8, 0));
            }
            else if ((predicate & 0x0f) == F_CC_T)
            {
                EMIT(ctx, orr_immed(dest, dest, 8, 0));
            }
            else
            {
                uint8_t tmp = RA_AllocARMRegister(ctx);
                EMIT(ctx, 
                    csetm(tmp, success_condition),
                    bfi(dest, tmp, 0, 8)
                );
                RA_FreeARMRegister(ctx, tmp);
            }
        }
        else
        {
            /* Load effective address */
            uint8_t tmp = RA_AllocARMRegister(ctx);

            if ((predicate & 0x0f) == F_CC_F)
            {
                EMIT(ctx, mov_immed_u16(tmp, 0, 0));
            }
            else if ((predicate & 0x0f) == F_CC_T)
            {
                EMIT(ctx, movn_immed_u16(tmp, 0, 0));
            }
            else
            {
                EMIT(ctx, csetm(tmp, success_condition)); 
            }

            EMIT_StoreToEffectiveAddress(ctx, 1, &tmp, opcode & 0x3f, &ext_count, 0);
            RA_FreeARMRegister(ctx, tmp);
        }

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
    }
    /* FSQRT */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0004 || (opcode2 & 0xa07b) == 0x0041))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSQRT\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, fsqrtd(fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 1, 0xff);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
#ifdef CM5_68060
            arithmetic_class(ctx, fpsr, fp_dst);
#endif
        }
    }
    /* FSUB */
    else if ((opcode & 0xffc0) == 0xf200 && ((opcode2 & 0xa07f) == 0x0028 || (opcode2 & 0xa07b) == 0x0068))
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSUB\n");
            shown = 1;
        }
        uint8_t fp_src = 0xff;
        uint8_t fp_dst = (opcode2 >> 7) & 7;
        uint8_t precision = 0;

        if (opcode2 & 0x0040) {
            if (opcode2 & 0x0004)
                precision = 8;
            else
                precision = 4;
        }

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegister(ctx, fp_dst);

        uint8_t old = begin_arithmetic(ctx, opcode, opcode2, fp_dst);
        EMIT(ctx, fsubd(fp_dst, fp_dst, fp_src));
        finish_arithmetic(ctx, precision, fp_dst, fp_src, old, 2 * (ext_count + 1), 0, 0xff);

        RA_SetDirtyFPURegister(ctx, fp_dst);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
#ifdef CM5_68060
            arithmetic_class(ctx, fpsr, fp_dst);
#endif
        }
    }
    /* FSIN */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x000e)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSIN\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)sin;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);
        
        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FCOS */
    else if ((opcode & 0xffc0) == 0xf200 && (opcode2 & 0xa07f) == 0x001d)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FCOS\n");
            shown = 1;
        }
        uint8_t fp_src = 0;
        uint8_t fp_dst = (opcode2 >> 7) & 7;

        FPU_FetchData(ctx, &fp_src, opcode, opcode2, &ext_count, 0);
        fp_dst = RA_MapFPURegisterForWrite(ctx, fp_dst);

        union {
            uint64_t u64;
            uint16_t u16[4];
        } u;

        u.u64 = (uintptr_t)cos;

        if (fp_src != 0) {
            EMIT(ctx, fcpyd(0, fp_src));
        }

        EMIT_SaveRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        EMIT(ctx, 
            mov64_immed_u16(0, u.u16[3], 0),
            movk64_immed_u16(0, u.u16[2], 1),
            movk64_immed_u16(0, u.u16[1], 2),
            movk64_immed_u16(0, u.u16[0], 3),

            blr(0),

            fcpyd(fp_dst, 0)
        );

        EMIT_RestoreRegFrame(ctx, RA_GetTempAllocMask() | REG_PROTECT);

        RA_FreeFPURegister(ctx, fp_src);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;

        if (FPSR_Update_Needed(ctx->tc_M68kCodePtr, 0))
        {
            uint8_t fpsr = RA_ModifyFPSR(ctx);

            EMIT(ctx, fcmpzd(fp_dst));
            EMIT_GetFPUFlags(ctx, fpsr);
        }

        EMIT(ctx, INSN_TO_LE(0xfffffff0));
    }
    /* FRESTORE */
    else if ((opcode & ~0x3f) == 0xf340 && 
             (opcode & 0x30) != 0x00 && 
             (opcode & 0x38) != 0x20 &&
             (opcode & 0x3f) <= 0x3b)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FRESTORE\n");
            shown = 1;
        }
        uint8_t tmp = -1;
        ext_count = 0;
        uint32_t *tmp_ptr;
        uint8_t fpcr = RA_ModifyFPCR(ctx);
        uint8_t fpsr = RA_ModifyFPSR(ctx);

#ifdef CM5_68060
        /* Validate before changing the FPU or consuming (An)+. */
        EMIT_FlushPC(ctx);
        uint8_t ea = 0xff;
        EMIT_LoadFromEffectiveAddress(ctx, 0, &ea, opcode & 63, &ext_count, 1, NULL);
        tmp = RA_AllocARMRegister(ctx);
        uint8_t base = RA_GetCTX(ctx);
        uint8_t word = RA_AllocARMRegister(ctx);
        EMIT(ctx, ldr_offset(ea, word, 0), ubfx(tmp, word, 8, 8),
            cmp_immed(tmp, 0), b_cc(A64_CC_EQ, 2),
            cmp_immed(tmp, 0x60));
        uint32_t *valid = ctx->tc_CodePtr++;
        EMIT(ctx, cmp_immed(tmp, 0xe0));
        uint32_t *exception = ctx->tc_CodePtr++;
        EMIT_Exception(ctx, VECTOR_FORMAT_ERROR, 0);
        EMIT_LocalExit(ctx, 1);
        *exception = b_cc(A64_CC_EQ, ctx->tc_CodePtr - exception);
        unsigned raw = __builtin_offsetof(struct M68KState, FPException);
        EMIT(ctx, str_offset(base, word, raw),
            ldr_offset(ea, word, 4), str_offset(base, word, raw+4),
            ldr_offset(ea, word, 8), str_offset(base, word, raw+8));
        *valid = b_cc(A64_CC_EQ, ctx->tc_CodePtr - valid);
        if ((opcode & 0x38) == 0x18) {
            EMIT(ctx, add_immed(ea, ea, 12));
            RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
        }
        RA_FreeARMRegister(ctx, ea);
        RA_FreeARMRegister(ctx, word);
        EMIT(ctx, lsl(tmp, tmp, 8),
            str_offset(base, tmp, __builtin_offsetof(struct M68KState, FPFrame)),
            str_offset(base, 31, __builtin_offsetof(struct M68KState, FPActive)),
            cmp_immed(tmp, 0));
#else
        EMIT_LoadFromEffectiveAddress(ctx, 4, &tmp, opcode & 0x3f, &ext_count, 0, NULL);
        // If Postincrement mode, eventually skip rest of the frame if IDLE was fetched
        if ((opcode & 0x38) == 0x18)
        {
            uint8_t An = RA_MapM68kRegister(ctx, 8 + (opcode & 7));
            uint8_t tmp2 = RA_AllocARMRegister(ctx);
            EMIT(ctx, 
                tst_immed(tmp, 8, 8),
                b_cc(A64_CC_EQ, 5),
                ubfx(tmp2, tmp, 16, 8),
                cmp_immed(tmp2, 0x18),
                b_cc(A64_CC_NE, 2),
                add_immed(An, An, 28 - 4)
            );
            RA_FreeARMRegister(ctx, tmp2);
        }

        // In case of NULL frame, reset FPU to vanilla state
        EMIT(ctx, tst_immed(tmp, 8, 8));
#endif
        tmp_ptr = ctx->tc_CodePtr++;

#ifdef CM5_STRICT_FP
        EMIT(ctx, str_offset(base, 31, __builtin_offsetof(struct M68KState, FPValid)));
#endif
        uint8_t tmp_nan = RA_AllocARMRegister(ctx);
        EMIT(ctx, movn64_immed_u16(tmp_nan, 0x8000, 3));

        for (int fp = 8; fp < 16; fp++)
            EMIT(ctx, mov_reg_to_simd(fp, TS_D, 0, tmp_nan)); //fmov_0(8);

        RA_FreeARMRegister(ctx, tmp_nan);

        EMIT(ctx, 
            mov_immed_u16(fpcr, 0, 0),
            mov_immed_u16(fpsr, 0, 0),

            get_fpcr(tmp),
            bic_immed(tmp, tmp, 2, 32 - 22),
            set_fpcr(tmp),
            mov_reg_to_simd(REG_FPIAR, 31)
        );

        *tmp_ptr = b_cc(A64_CC_NE, ctx->tc_CodePtr - tmp_ptr);

        RA_FreeARMRegister(ctx, tmp);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
        EMIT_FlushPC(ctx);
    }
    /* FSAVE */
    else if ((opcode & ~0x3f) == 0xf300 && 
             (opcode & 0x30) != 0x00 && 
             (opcode & 0x38) != 0x18 &&
             (opcode & 0x3f) <= 0x39)
    {
        static int shown = 0;
        if (!shown) {
            kprintf("FSAVE\n");
            shown = 1;
        }
        uint8_t tmp = RA_AllocARMRegister(ctx);
        
        ext_count = 0;

#ifdef CM5_68060
        uint8_t ea = 0xff;
        EMIT_LoadFromEffectiveAddress(ctx, 0, &ea, opcode & 63, &ext_count, 1, NULL);
        if ((opcode & 0x38) == 0x20) {
            EMIT(ctx, sub_immed(ea, ea, 12));
            RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
        }
        uint8_t base = RA_GetCTX(ctx);
        unsigned frame = __builtin_offsetof(struct M68KState, FPFrame);
        unsigned raw = __builtin_offsetof(struct M68KState, FPException);
        EMIT(ctx, ldr_offset(base, tmp, frame), tbnz(tmp, 15, 5),
            str_offset(ea, tmp, 0), str_offset(ea, 31, 4), str_offset(ea, 31, 8),
            b(9),
            ldr_offset(base, tmp, raw), str_offset(ea, tmp, 0),
            ldr_offset(base, tmp, raw+4), str_offset(ea, tmp, 4),
            ldr_offset(base, tmp, raw+8), str_offset(ea, tmp, 8),
            mov_immed_u16(tmp, 0x6000, 0), str_offset(base, tmp, frame));
        RA_FreeARMRegister(ctx, ea);
#else
        EMIT(ctx, mov_immed_u16(tmp, 0x4100, 1));
        EMIT_StoreToEffectiveAddress(ctx, 4, &tmp, opcode & 0x3f, &ext_count, 0);
#endif
        RA_FreeARMRegister(ctx, tmp);

        EMIT_AdvancePC(ctx, 2 * (ext_count + 1));
        ctx->tc_M68kCodePtr += ext_count;
    }
    else
    {
        EMIT_FlushPC(ctx);
        EMIT_InjectDebugString(ctx, "[JIT] opcode %04x:%04x at %08x not implemented\n", opcode, opcode2, ctx->tc_M68kCodePtr - 1);
        EMIT_Exception(ctx, VECTOR_LINE_F, 0);
        EMIT(ctx, INSN_TO_LE(0xffffffff));
    }

    return insn_consumed;
}

#ifdef CM5_68060
/* Compute the operand address before advancing PC. Leave An untouched
   so a software handler can retry the faulting instruction. */
void EMIT_FPTrap(struct TranslatorContext *ctx, uint16_t op, uint8_t format)
{
    uint16_t *pc = ctx->tc_M68kCodePtr;
    uint16_t ext = cache_read_16(ICACHE, (uintptr_t)(pc+1));
    uint8_t ea = op & 63;
    uint8_t reg = 31;
    int save = (op & 0xff80) == 0xf300;
    int memory = save || (op & 0xffc0) == 0xf240 ||
        ((op & 0xffc0) == 0xf200 && (ext & 0xe000) && (ext & 0xfc00) != 0x5c00);
    if (memory && ea >= 16 && ea < 60 && (op < 0xf27a || op > 0xf27c)) {
        uint8_t words = !save;
        ctx->tc_M68kCodePtr++;
        reg = 0xff;
        EMIT_LoadFromEffectiveAddress(ctx, 0, &reg, ea, &words, 1, NULL);
        ctx->tc_M68kCodePtr = pc;
        if ((ea >> 3) == 4) {
            uint8_t tmp = RA_AllocARMRegister(ctx);
            unsigned bytes = m060_fp_bytes(op, ext);
            if (bytes == 1 && ea == 39) bytes = 2;
            EMIT(ctx, sub_immed(tmp, reg, bytes));
            reg = tmp;
        }
    }
    /* The software package fetches the opcode through FPIAR on entry.
     * A translated constant alone does not update the live register. */
    if (format == 2) EMIT(ctx, mov_reg_to_simd(REG_FPIAR, REG_PC));
    EMIT(ctx, add_immed(REG_PC, REG_PC, 2 * M68K_GetLineFLength(pc)));
    unsigned vector = VECTOR_LINE_F;
    if (format == 2) {
        val_FPIAR = (uint32_t)(uintptr_t)pc;
        if (m060_fp_decode(op, ext) == FP_PACKED)
            vector = 55 * 4;
    }
    EMIT_RegisterFrame(ctx, vector, format, reg, (uint32_t)(uintptr_t)pc);
    if (reg != 31) RA_FreeARMRegister(ctx, reg);
}
#endif

int DisableFPU = 0;

#ifdef CM5_STRICT_FP
static uint32_t strict_op(unsigned op, uint8_t tmp, uint8_t dst, uint8_t src)
{
    switch (op) {
        case 0x22: case 0x66: return faddd(tmp,dst,src);
        case 0x28: case 0x6c: return fsubd(tmp,dst,src);
        case 0x23: case 0x67: return fmuld(tmp,dst,src);
        case 0x20: case 0x64: return fdivd(tmp,dst,src);
        case 4: case 0x45: return fsqrtd(tmp,src);
        default: return 0;
    }
}

/* X1 contains the final normal result. Only N can be set. */
static void strict_status(struct TranslatorContext *ctx, uint8_t status)
{
    EMIT(ctx, bic_immed(status,status,8,24), bic_immed(status,status,4,8),
         lsr64(1,1,63), bfi(status,1,FPSRB_N,1), mov_reg_to_simd(REG_FPIAR,REG_PC));
}

#ifdef CM5_060_HYBRID
/* Include write-only destinations (sqrt) too. A fast commit updates the
 * binary64 mirror only, so it must never leave a stale extended shadow. */
static unsigned strict_registers(unsigned ext)
{
    return (1u<<((ext>>10)&7)) | (1u<<((ext>>7)&7));
}
#endif

/* Single-destination chains check op one before speculating so early
 * misses stay cheap. Independent arithmetic streams share a single FPSR
 * check including op one. Both paths replay with uncommitted inputs intact.
 * Never cross a translation limit, interrupt poll or control transfer. */
static void strict_group(struct TranslatorContext *ctx, uint8_t status, uint8_t control, unsigned passes)
{
    struct FPBatch *p=&ctx->tc_FPBatch;
    unsigned n=p->count;
    if (n!=4 && n!=8 && n!=16 && n!=20 && n!=32) return;
    /* At most 8 live-input checks (4 words each), 32 operations,
     * 5 additional result checks (5 words each), 6 copies and 16 words
     * of guards, branches and final status, plus 4 for the shadow mask. */
    if (ctx->tc_CodeEnd-ctx->tc_CodePtr<136+(int)((passes-1)*n)) return;
    uint8_t map[8], scratch[6], used=0, live=0, dirty=0;
    for (unsigned i=0;i<8;i++) map[i]=RA_MapFPURegister(ctx,i);
    /* A nonfinite add/sub/multiply operand propagates to a final
     * destination or raises an ARM exception. Division can consume
     * infinity and sqrt can overwrite a register, so retain their
     * live-input checks. */
    bool whole=n>=8;
    unsigned destinations=0;
    for (unsigned i=0;i<n;i++) {
        unsigned op=p->ops[i]&127;
        if (op!=0x22 && op!=0x28 && op!=0x23) whole=false;
        destinations |= 1u<<((p->ops[i]>>7)&7);
    }
    if (__builtin_popcount(destinations)<2) whole=false;
    if (passes>1 && !whole) return;
    unsigned start=whole ? 0 : 1;
    for (unsigned i=start;i<n;i++) {
        unsigned ext=p->ops[i], dst=(ext>>7)&7, src=(ext>>10)&7;
        unsigned reads=(1u<<src) | ((ext&127)==4 ? 0 : 1u<<dst);
        live |= reads & ~dirty;
        dirty |= 1u<<dst;
    }
    unsigned need=__builtin_popcount(dirty);
    if (need>6) return;
    while (used<need) {
        uint8_t reg=RA_AllocFPURegister(ctx);
        if (reg==0xff) goto release;
        scratch[used++]=reg;
    }

    uint32_t *skip=ctx->tc_CodePtr++;
    uint32_t *retry=p->gate+1;
#ifdef CM5_060_HYBRID
    if (passes>1) {
        /* Reuse the original group (including its host FPSR clear)
         * on any miss. No guest state has changed at this point. */
        retry=p->loop.fallback;
        *p->loop.first=b(ctx->tc_CodePtr-p->loop.first);
        uint8_t reg=RA_MapM68kRegister(ctx,p->loop.counter);
        EMIT(ctx, subs_immed(31,reg,passes));
        EMIT(ctx, b_cc(A64_CC_CC,retry-ctx->tc_CodePtr));
        EMIT(ctx, msr(31,3,3,4,4,1));
    } else
#endif
    if (whole) {
        /* Re-enter before the first scalar precision check, bypassing
         * our own branch. Disable any earlier second-op speculation. */
        p->gate[0]=p->gate[1]=nop();
        retry=ctx->tc_CodePtr;
        EMIT(ctx, msr(31,3,3,4,4,1));
        EMIT(ctx, b(p->first+1-ctx->tc_CodePtr));
        *p->first=b(ctx->tc_CodePtr-p->first);
#ifdef CM5_060_HYBRID
        p->body=ctx->tc_CodePtr;
#endif
        EMIT(ctx, msr(31,3,3,4,4,1));
    } else {
        *p->first=msr(31,3,3,4,4,1);
        *p->gate=b(ctx->tc_CodePtr-p->gate);
        *retry=msr(31,3,3,4,4,1);
    }
    /* Extended precision only. An exact binary64 subnormal may still
     * require a 060 underflow trap at double precision. */
    EMIT(ctx, ubfx(0,control,6,2));
    EMIT(ctx, cbnz(0,retry-ctx->tc_CodePtr));
#ifdef CM5_060_HYBRID
    /* Both gates follow the first shadow guard. Validate the remaining
     * registers only. An unrelated shadow must not force scalar replay. */
    unsigned extra=(live|dirty) & ~strict_registers(p->ops[0]);
    if (extra) {
        /* The first gate still has the full shadow mask in W1.
         * Scalar replay and second-op groups need a fresh load. */
        if (passes>1)
            EMIT(ctx,mov_immed_u16(0,extra,0),and_reg(0,0,1,LSL,0));
        else {
            uint8_t base=RA_GetCTX(ctx);
            EMIT(ctx,ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPValid)),
                 mov_immed_u16(1,extra,0),and_reg(0,0,1,LSL,0));
        }
        EMIT(ctx, cbnz(0,retry-ctx->tc_CodePtr));
    }
#endif
    /* NULL restores may leave NaNs even with no extended shadow.
     * Exclude nonfinite live inputs before an overwrite can hide them. */
    for (unsigned i=0;i<8;i++) if (!whole && (live&(1u<<i))) {
        EMIT(ctx, mov_simd_to_reg(0,map[i],TS_D,0), ubfx64(0,0,52,11), sub_immed(0,0,2047));
        EMIT(ctx, cbz(0,retry-ctx->tc_CodePtr));
    }

#ifdef CM5_060_HYBRID
    if (passes>1) p->loop.arithmetic=ctx->tc_CodePtr;
#endif
    unsigned next=0, last=0, assigned=0;
    for (unsigned i=start;i<n*passes;i++) {
        unsigned ext=p->ops[i%n], dst=(ext>>7)&7;
        uint8_t a=map[dst], breg=map[(ext>>10)&7];
        if (!(assigned&(1u<<dst))) {
            map[dst]=scratch[next++];
            assigned |= 1u<<dst;
        }
        last=map[dst];
        EMIT(ctx, strict_op(ext&127,last,a,breg));
    }
    if (passes>1) {
        /* Keep LS while FPSR is clear and every exponent is in 1..2046.
         * Zero wraps on subtraction. C=1,Z=0 keeps any miss sticky.
         * Retain the final sign in X1 for the guest condition codes. */
        EMIT(ctx,mrs(0,3,3,4,4,1),cmp_immed(0,0),mov_immed_u16(0,2045,0));
        for (unsigned i=0;i<8;i++) if (dirty&(1u<<i)) {
            unsigned reg=map[i]==last ? 1 : 2;
            EMIT(ctx,mov_simd_to_reg(reg,map[i],TS_D,0),ubfx64(2,reg,52,11),
                 sub_immed(2,2,1),ccmp_reg(2,0,2,A64_CC_LS));
        }
        EMIT(ctx,b_cc(A64_CC_HI,retry-ctx->tc_CodePtr));
    } else {
        EMIT(ctx, mrs(0,3,3,4,4,1), mov_simd_to_reg(1,last,TS_D,0), ubfx64(2,1,52,11));
        EMIT(ctx, cbnz(0,retry-ctx->tc_CodePtr));
        EMIT(ctx, cbz(2,retry-ctx->tc_CodePtr));
        EMIT(ctx, sub_immed(2,2,2047));
        EMIT(ctx, cbz(2,retry-ctx->tc_CodePtr));
        /* Cancellation may leave an exact zero in a different destination
         * from the final result. ARM and guest rounding directions can differ
         * without any FPSR exception. Replay before committing any register. */
        for (unsigned i=0;i<8;i++) if ((dirty&(1u<<i)) && map[i]!=last) {
            EMIT(ctx, mov_simd_to_reg(0,map[i],TS_D,0), ubfx64(0,0,52,11));
            EMIT(ctx, cbz(0,retry-ctx->tc_CodePtr));
            if (whole) {
                EMIT(ctx, sub_immed(0,0,2047));
                EMIT(ctx, cbz(0,retry-ctx->tc_CodePtr));
            }
        }
    }
    for (unsigned i=0;i<8;i++) if (dirty&(1u<<i))
        EMIT(ctx, fcpyd(RA_MapFPURegister(ctx,i),map[i]));
    /* Each taken back edge returns to the same PC. */
    EMIT(ctx, add_immed(REG_PC,REG_PC,4*(n-1-start)));
    strict_status(ctx,status);
#ifdef CM5_060_HYBRID
    if (passes>1) {
        p->loop.back=ctx->tc_CodePtr;
        EMIT(ctx,nop());
        /* Skip only the earlier decrements. The last SUBQ and BNE
         * still produce integer flags and the normal exit path. */
        if (p->loop.cc==0xff && RA_IsCCLoaded())
            EMIT(ctx, mov_simd_to_reg(RA_GetCC(ctx),REG_SR));
        uint8_t reg=RA_MapM68kRegister(ctx,p->loop.counter);
        EMIT(ctx, sub_immed(reg,reg,passes-1), add_immed(REG_PC,REG_PC,4));
    }
#endif
    *skip=b(ctx->tc_CodePtr-skip);
release:
    while (used) RA_FreeFPURegister(ctx,scratch[--used]);
}

#ifdef CM5_060_HYBRID
/* A trace can skip only identical FP steps interleaved with a single
 * register quick operation. Leave the last quick instruction and branch
 * to the normal emitter: it owns all integer flags and the exit PC. */
enum { SP_IDLE, SP_START, SP_QUICK, SP_NEXT, SP_BACK, SP_REPEAT };

static void hybrid_group(struct TranslatorContext *ctx, struct FPSpan *s)
{
    unsigned n=s->count;
    if ((n!=4 && n!=8 && n!=16) || ctx->tc_CodeEnd-ctx->tc_CodePtr<80)
        return;
    uint8_t tmp=RA_AllocFPURegister(ctx);
    if (tmp==0xff) return;
    uint8_t dst=RA_MapFPURegister(ctx,(s->ext>>7)&7);
    uint8_t src=RA_MapFPURegister(ctx,(s->ext>>10)&7);
    uint8_t reg=RA_MapM68kRegister(ctx,s->quick&7);
    uint32_t *skip=ctx->tc_CodePtr++;
    /* Gate replaces the first clear, after the active and shadow checks.
     * On any miss start again at the original scalar precision guard. */
    uint32_t *retry=ctx->tc_CodePtr;
    EMIT(ctx, msr(31,3,3,4,4,1));
    EMIT(ctx, b(s->gate+1-ctx->tc_CodePtr));
    *s->gate=b(ctx->tc_CodePtr-s->gate);
    if (s->loop) {
        EMIT(ctx, subs_immed(31,reg,n));
        EMIT(ctx, b_cc(A64_CC_CC,retry-ctx->tc_CodePtr));
    }
    /* One guarded version for extended FPCR precision. All rounding
     * directions and exception enables remain valid for exact results.
     * Every operation reuses the same input mask. No state is written
     * until the cumulative ARM flags and final exponent pass. */
    EMIT(ctx, ubfx(0,s->control,6,2));
    EMIT(ctx, cbnz(0,retry-ctx->tc_CodePtr));
    EMIT(ctx, msr(31,3,3,4,4,1));
    for(unsigned i=0;i<n;i++) {
        uint8_t a=i ? tmp : dst;
        EMIT(ctx, strict_op(s->ext&127,tmp,a,src==dst ? a : src));
    }
    EMIT(ctx, mrs(0,3,3,4,4,1), mov_simd_to_reg(1,tmp,TS_D,0),
         ubfx64(2,1,52,11));
    EMIT(ctx, cbnz(0,retry-ctx->tc_CodePtr));
    EMIT(ctx, cbz(2,retry-ctx->tc_CodePtr));
    EMIT(ctx, sub_immed(2,2,2047));
    EMIT(ctx, cbz(2,retry-ctx->tc_CodePtr));

    /* A repeated add/sub with a fixed source is monotone. A sign
     * change can hide exact cancellation (including a signed zero).
     * Replay those cases at the original instruction boundary. */
    if ((s->ext&127)==0x22 || (s->ext&127)==0x28) {
        EMIT(ctx, mov_simd_to_reg(0,dst,TS_D,0), eor64_reg(0,0,1,LSL,0),
             lsr64(0,0,63));
        EMIT(ctx, cbnz(0,retry-ctx->tc_CodePtr));
    }
    /* Restore a lazy SR load skipped on the first pass. The remaining
     * quick operation overwrites XNZVC without reading incoming flags. */
    if (!s->cc && RA_IsCCLoaded())
        EMIT(ctx, mov_simd_to_reg(RA_GetCC(ctx),REG_SR));
    if (!s->loop)
        EMIT(ctx, add_immed(REG_PC,REG_PC,6*(n-1)));
    EMIT(ctx, fcpyd(dst,tmp));
    strict_status(ctx,s->status);
    if (s->quick&0x100)
        EMIT(ctx, sub_immed(reg,reg,n-1));
    else
        EMIT(ctx, add_immed(reg,reg,n-1));
    *skip=b(ctx->tc_CodePtr-skip);
    RA_FreeFPURegister(ctx,tmp);
}

/* Match a register-only body followed by SUBQ.L #1,Dn and BNE
 * to its first instruction. Require each copy to have been translated
 * normally, with no callbacks or intervening opcodes. No lookahead,
 * new back edges or changes to the interrupt/throttle polling interval. */
enum { LOOP_IDLE, LOOP_BRANCH, LOOP_HEAD, LOOP_BODY };
static void counted_step(struct TranslatorContext *ctx, uint16_t op)
{
    struct FPBatch *p=&ctx->tc_FPBatch;
    __typeof__(p->loop) *l=&p->loop;
    uint16_t *pc=ctx->tc_M68kCodePtr;
    unsigned stage=l->stage;
    l->stage=LOOP_IDLE;
    /* Let EMIT_Bcc decode the displacement (including BNE.W).
     * Only the exact resolved back edge can advance to LOOP_BODY. */
    if (stage==LOOP_BRANCH && pc==l->tail+1 && (op&0xff00)==0x6600) {
        l->stage=LOOP_HEAD;
        return;
    }
    if (op==0xf200) {
        if ((stage==LOOP_HEAD && pc==l->tail-2*l->count) ||
            (stage==LOOP_BODY && pc==p->exact_next && ctx->tc_CodePtr==p->exact_end))
            l->stage=LOOP_BODY;
        return;
    }
    if ((op&0xfff8)!=0x5380 || !p->body || !p->count ||
        pc!=p->exact_next || ctx->tc_CodePtr!=p->exact_end) return;
    unsigned n=p->count;
    uint8_t cc=RA_IsCCLoaded() ? RA_GetCC(ctx) : 0xff;
    uint8_t control=RA_GetFPCR(ctx), status=RA_ModifyFPSR(ctx), base=RA_TryCTX(ctx);
    bool match=stage==LOOP_BODY && pc==l->tail && n==l->count &&
               (op&7)==l->counter && control==l->control && status==l->status &&
               base==l->base && (l->cc==0xff || l->cc==cc) && l->passes<8;
    for (unsigned i=0;match && i<n;i++) match=p->ops[i]==l->ops[i];
    l->back=NULL;
    if (!match) {
        l->first=p->first;
        l->fallback=p->body;
        l->tail=pc;
        l->count=n;
        l->passes=1;
        l->counter=op&7;
        l->cc=cc;
        l->control=control;
        l->status=status;
        l->base=base;
        for (unsigned i=0;i<n;i++) l->ops[i]=p->ops[i];
    } else {
        ++l->passes;
        /* The normal path may still have the last four bytes pending. */
        EMIT_FlushPC(ctx);
        strict_group(ctx,status,control,l->passes);
    }
    l->stage=LOOP_BRANCH;
}

/* Link only an entire translation consisting of complete counted passes.
 * An exact commit proves the input shadows are still clear, FPSR is
 * clean and FPCR is unchanged. Poll at the same guest boundary as the
 * ordinary epilogue. Any pending work uses the normal SUBQ/BNE path. */
void EMIT_HybridBackedge(struct TranslatorContext *ctx, unsigned instructions)
{
    __typeof__(ctx->tc_FPBatch.loop) *l=&ctx->tc_FPBatch.loop;
    if (!l->back || l->stage!=LOOP_HEAD || l->cc!=0xff ||
        ctx->tc_M68kCodePtr!=ctx->tc_M68kCodeStart ||
        l->tail-2*l->count!=ctx->tc_M68kCodeStart ||
        instructions!=l->passes*(l->count+2u) || l->base==0xff ||
        ctx->tc_CodeEnd-ctx->tc_CodePtr<32) return;
    uint8_t reg=RA_MapM68kRegister(ctx,l->counter);
    uint32_t *skip=ctx->tc_CodePtr++;
    uint32_t *normal=l->back+1;
    *l->back=b(ctx->tc_CodePtr-l->back);
    /* Only positive counters with a whole next batch remaining.
     * Every skipped decrement therefore clears XNZVC. */
    EMIT(ctx,cmp_immed(reg,2*l->passes));
    EMIT(ctx,b_cc(A64_CC_LT,normal-ctx->tc_CodePtr));
    EMIT(ctx,ldr64_offset(l->base,0,__builtin_offsetof(struct M68KState,INT64)),
         ldrb_offset(l->base,1,__builtin_offsetof(struct M68KState,THROTTLE)),
         orr64_reg(0,0,1,LSL,0));
    EMIT(ctx,cbnz_64(0,normal-ctx->tc_CodePtr));
#if EMU68_INSN_COUNTER
    EMIT(ctx,mov_simd_to_reg(0,CTX_INSN_COUNT),add64_immed(0,0,instructions),
         mov_reg_to_simd(CTX_INSN_COUNT,0));
#endif
    /* Materialise the previous pass for precise replay on a later miss.
     * FPSR stays in its allocated register until the ordinary exit. */
    EMIT(ctx,mov_simd_to_reg(0,REG_SR),bic_immed(0,0,5,0),
         mov_reg_to_simd(REG_SR,0),sub_immed(reg,reg,l->passes),
         sub_immed(REG_PC,REG_PC,4*(l->count-1)));
    EMIT(ctx,b(l->arithmetic-ctx->tc_CodePtr));
    *skip=b(ctx->tc_CodePtr-skip);
}

#if defined(CM5_RELAXED_FP64) && defined(CM5_FP_LOOP_JOIN)
/* Recognise two independent copied products followed by a reduction.
 * Require distinct temporaries, no destructive input aliases and no
 * dependence between the products. No fixed registers or constants. */
static bool hybrid_pair(const uint16_t *ops, unsigned n, uint8_t *in, uint8_t *out)
{
    if (n!=6) return false;
    unsigned dirty=0;
    for (unsigned i=0;i<3;i++) {
        unsigned move=ops[2*i], op=ops[2*i+1];
        unsigned d=(move>>7)&7, a=(move>>10)&7, b=(op>>10)&7;
        if ((move&127) || ((op>>7)&7)!=d || (dirty&(1u<<d))) return false;
        if (i<2) {
            if ((op&127)!=0x27) return false;
            in[i*2]=a;
            in[i*2+1]=b==d ? a : b;
        } else if ((op&127)!=0x22 || a!=out[0] || b!=out[1]) return false;
        out[i]=d;
        dirty|=1u<<d;
    }
    for (unsigned i=0;i<4;i++) if (dirty&(1u<<in[i])) return false;
    return true;
}

#ifdef CM5_FP_PHASES
/* Diagnostic only. Single execution-core writer. Word zero of slot
 * zero holds the cursor. Read after the workload has stopped. */
volatile uint32_t live_ticks[256][8];
static void hybrid_stamp(struct TranslatorContext *ctx,unsigned phase)
{
    uintptr_t addr=(uintptr_t)live_ticks;
    EMIT(ctx,mrs(2,3,3,9,13,0),mov64_immed_u16(1,addr&65535,0),
         movk64_immed_u16(1,(addr>>16)&65535,1),
         movk64_immed_u16(1,(addr>>32)&65535,2),
         movk64_immed_u16(1,addr>>48,3),ldr_offset(1,0,0));
    if (!phase)
        EMIT(ctx,add_immed(0,0,1),ubfx64(0,0,0,8),str_offset(1,0,0));
    EMIT(ctx,add64_reg(1,1,0,LSL,5),str_offset(1,2,4+4*phase));
}
#endif

/* Read the previous bank until a guest register is defined. The
 * initial update is unconditional. Repeats can forward a product
 * already issued in parallel with the reduction. */
static void hybrid_update(struct TranslatorContext *ctx, const uint8_t src[8],
                          const uint8_t dst[8], unsigned start)
{
    __typeof__(ctx->tc_FPBatch.expr) *e=&ctx->tc_FPBatch.expr;
    uint8_t live[8];
    for (unsigned i=0;i<8;i++) live[i]=src[i];
    for (unsigned i=0;i<3;i++) {
        unsigned d=ctx->tc_FPBatch.repeat.out[i];
        live[d]=dst[d];
    }
    if (start) {
        unsigned d=(e->ops[0]>>7)&7;
        live[d]=dst[d];
    }
    for (unsigned i=start;i<e->n;i++) {
        unsigned w=e->ops[i], k=w&127, d=(w>>7)&7;
        uint8_t x=live[d], y=live[(w>>10)&7], z=dst[d];
        /* A rounded product is bounded here. Doubling is exact even
         * for signed zero. Fuse only if the temporary dies before any
         * other use and the addend survives loading 2 into the target. */
        if (k==0x22 && ((w>>10)&7)==d && i+3<e->n) {
            unsigned copy=e->ops[i+1], add=e->ops[i+2];
            unsigned t=(copy>>7)&7, a=(add>>10)&7;
            if (!(copy&127) && ((copy>>10)&7)==d && t!=d &&
                (add&127)==0x22 && ((add>>7)&7)==t && a!=t && a!=d) {
                bool dead=false;
                for (unsigned j=i+3;j<e->n;j++) {
                    unsigned next=e->ops[j];
                    if (((next>>10)&7)==d) break;
                    if (((next>>7)&7)==d) {
                        dead=!(next&127);
                        break;
                    }
                }
                if (dead) {
                    EMIT(ctx,fmov_f64(dst[t],0),fmaddd(dst[t],x,dst[t],live[a]));
                    live[t]=dst[t];
                    i+=2;
                    continue;
                }
            }
        }
        if (!k && i+1<e->n && ((e->ops[i+1]>>7)&7)==d && (e->ops[i+1]&127)) {
            w=e->ops[++i];
            k=w&127;
            x=y;
            if (((w>>10)&7)!=d) y=live[(w>>10)&7];
        }
        if (!k) EMIT(ctx,fcpyd(z,y));
        else if (k==0x27) EMIT(ctx,fmuld(z,x,y),fcvtsd(z,z),fcvtds(z,z));
        else EMIT(ctx,strict_op(k,z,x,y));
        live[d]=z;
    }
}

#ifdef CM5_FP_PAIR
#include "fp_pair.h"
#endif

/* A successful bridge already checked both groups, FPCR, FPActive and
 * all extended shadows. Repeat only the uninterrupted register path.
 * An early exit always finishes the last committed update via its real
 * status/PC and integer tail, including X, before taking another branch. */
static void hybrid_repeat(struct TranslatorContext *ctx, uint16_t op)
{
    struct FPBatch *p=&ctx->tc_FPBatch;
    __typeof__(p->repeat) *r=&p->repeat;
    __typeof__(p->expr) *e=&p->expr;
    if (!r->entry) return;
    if (ctx->tc_M68kCodePtr!=r->tail+r->stage) goto cancel;
    switch (r->stage) {
    case 0:
        if ((op&0xfff8)!=0x5280 || ctx->tc_CodePtr!=p->mixed_end ||
            !e->gate || e->end!=r->end) goto cancel;
        r->counter=op&7;
        ++r->stage;
        return;
    case 1:
        if ((op&0xf100)!=0x7000 || (op&255)<2 || (op&255)>127 ||
            ((op>>9)&7)==r->counter) goto cancel;
        r->limit=op&255;
        r->bound=(op>>9)&7;
        ++r->stage;
        return;
    case 2:
        if (op!=(0xb080|(r->bound<<9)|r->counter)) goto cancel;
        ++r->stage;
        return;
    }
    unsigned words=2*(6+e->n)+6+4;
    if ((op>>8)!=0x66 || (int8_t)op!=-2*(int)words ||
        ctx->tc_CodeEnd-ctx->tc_CodePtr<ctx->tc_PendingWords+256 ||
        *r->entry!=add_immed(REG_PC,REG_PC,16)) goto cancel;
    /* Only the pair inputs may carry a changed value back. A separate
     * accumulator would need its own range guard on every pass. */
    unsigned writes=e->dirty;
    for (unsigned i=0;i<3;i++) writes|=1u<<r->out[i];
    if (__builtin_popcount(writes)>5 ||
        !(p->bridge.known & e->dirty) ||
        (e->live & e->dirty & ~p->bridge.shadows)) goto cancel;
    uint8_t counter=RA_MapM68kRegister(ctx,r->counter);
    uint8_t map[8], tmp[5], used=0;
    for (unsigned i=0;i<8;i++) map[i]=RA_MapFPURegister(ctx,i);
    /* D2..D7 are scratch between instructions. Keep the bridge's
     * immediate compare operand live until the final iteration. */
    for (unsigned i=2;i<8 && used<5;i++)
        if (i!=r->constant) tmp[used++]=i;
    uint32_t *skip=ctx->tc_CodePtr++;
    *r->entry=b(ctx->tc_CodePtr-r->entry);
    /* A leading product of two already checked inputs is independent
     * of the reduction. On repeats issue all three multiplies together
     * and commit the third only after the compare has succeeded. */
    unsigned lead=e->ops[0], x0=(lead>>7)&7, y0=(lead>>10)&7;
    bool overlap=(lead&127)==0x27 && (p->bridge.known&(1u<<x0)) &&
                 (p->bridge.known&(1u<<y0));
#ifdef CM5_FP_PHASES
    extern uint32_t live_anchor;
    bool sample=live_anchor && (uint32_t)(uintptr_t)r->tail==live_anchor+90;
    if (sample) hybrid_stamp(ctx,2);
#endif
    hybrid_update(ctx,map,map,0);
#ifdef CM5_FP_PAIR
    uint32_t *paired=hybrid_parallel(ctx,map,counter);
#endif
    /* Alternate the architectural and scratch banks. On a side exit
     * only the last completed bank belongs to the guest, even if the
     * failed iteration has already overwritten every destination. */
    uint8_t shadow[8];
    for (unsigned i=0,j=0;i<8;i++)
        shadow[i]=(writes&(1u<<i)) ? tmp[j++] : map[i];
#if EMU68_INSN_COUNTER
    /* No helper calls inside this loop. X0 holds the count until exit. */
    EMIT(ctx,mov_simd_to_reg(0,CTX_INSN_COUNT));
#endif
    uint32_t *again=ctx->tc_CodePtr++;
    uint32_t *restore=ctx->tc_CodePtr;
#if EMU68_INSN_COUNTER
    /* The shadow bank has one more completed iteration than X0. */
    EMIT(ctx,add64_immed(0,0,12+e->n));
#endif
    for (unsigned i=0;i<8;i++) if (writes&(1u<<i))
        EMIT(ctx,fcpyd(map[i],shadow[i]));
    uint32_t *finish=ctx->tc_CodePtr;
#ifdef CM5_FP_PAIR
    if (paired) *paired=b(finish-paired);
#endif
#if EMU68_INSN_COUNTER
    EMIT(ctx,mov_reg_to_simd(CTX_INSN_COUNT,0));
#endif
#ifdef CM5_FP_PHASES
    if (sample) hybrid_stamp(ctx,3);
#endif
    EMIT(ctx,add_immed(REG_PC,REG_PC,16+4*(e->n-1)));
    EMIT(ctx,b(e->flags-ctx->tc_CodePtr));
    uint32_t *top=ctx->tc_CodePtr, *zero[2][8]={0};
    *again=b(top-again);
    for (unsigned pass=0;pass<2;pass++) {
        const uint8_t *src=pass ? shadow : map, *dst=pass ? map : shadow;
        uint32_t *exit=pass ? restore : finish;
        EMIT(ctx,cmp_immed(counter,r->limit-1));
        EMIT(ctx,b_cc(A64_CC_CS,exit-ctx->tc_CodePtr));
        EMIT(ctx,ldr64_offset(e->base,2,__builtin_offsetof(struct M68KState,INT64)),
             ldrb_offset(e->base,1,__builtin_offsetof(struct M68KState,THROTTLE)),
             orr64_reg(2,2,1,LSL,0));
        EMIT(ctx,cbnz_64(2,exit-ctx->tc_CodePtr));
        /* Bound magnitudes to [2^-30,2^29) or signed zero. Both rounded
         * products fit the next range guard. The reduction result may
         * cancel, so the update must not consume that register. */
        /* Keep signed zero legal without testing the significand on the
         * common normal path. A nonzero subnormal must still leave. */
        /* A read-only input need only pass the narrower repeat
         * bound on the first bank. The second bank cannot change it. */
        unsigned validate=p->bridge.known;
        if (pass) validate&=writes;
        for (unsigned i=0;i<8;i++) if (validate&(1u<<i)) {
            EMIT(ctx,mov_simd_to_reg(1,src[i],TS_D,0),ubfx64(2,1,52,11),
                 sub_immed(2,2,993),cmp_immed(2,58));
            zero[pass][i]=ctx->tc_CodePtr++;
        }
        uint8_t a=dst[r->out[0]], b0=dst[r->out[1]], sum=dst[r->out[2]], z=dst[x0];
        EMIT(ctx,fmuld(a,src[r->in[0]],src[r->in[1]]),
             fmuld(b0,src[r->in[2]],src[r->in[3]]));
        if (overlap) EMIT(ctx,fmuld(z,src[x0],src[y0]));
        EMIT(ctx,fcvtsd(a,a),fcvtsd(b0,b0));
        if (overlap) EMIT(ctx,fcvtsd(z,z));
        EMIT(ctx,fcvtds(a,a),fcvtds(b0,b0));
        if (overlap) EMIT(ctx,fcvtds(z,z));
        EMIT(ctx,faddd(sum,a,b0),fcmpd(sum,r->constant));
        hybrid_update(ctx,src,dst,overlap);
        EMIT(ctx,b_cc(A64_CC_GT,exit-ctx->tc_CodePtr));
        EMIT(ctx,add_immed(counter,counter,1));
#if EMU68_INSN_COUNTER
        if (pass) EMIT(ctx,add64_immed(0,0,2*(12+e->n)));
#endif
    }
    EMIT(ctx,b(top-ctx->tc_CodePtr));
    for (unsigned pass=0;pass<2;pass++) {
        uint32_t *exit=pass ? restore : finish;
        for (unsigned i=0;i<8;i++) if (zero[pass][i]) {
            uint32_t *check=zero[pass][i];
            *check=b_cc(A64_CC_HI,ctx->tc_CodePtr-check);
            EMIT(ctx,lsl64(2,1,1));
            EMIT(ctx,cbz_64(2,check+1-ctx->tc_CodePtr));
            EMIT(ctx,b(exit-ctx->tc_CodePtr));
        }
    }
    *skip=b(ctx->tc_CodePtr-skip);
    r->emitted=1;
cancel:
    r->entry=NULL;
}
#endif

/* Called only on fetched opcodes, never look past the translation window.
 * Any unexpected instruction, PC or side exit breaks the candidate. */
void EMIT_HybridStep(struct TranslatorContext *ctx, uint16_t op)
{
#if defined(CM5_RELAXED_FP64) && defined(CM5_FP_LOOP_JOIN)
    hybrid_repeat(ctx,op);
#ifdef CM5_FP_PHASES
    extern uint32_t live_anchor;
    if (live_anchor && ctx->tc_CodeEnd-ctx->tc_CodePtr>ctx->tc_PendingWords+64) {
        unsigned offset=(uint32_t)(uintptr_t)ctx->tc_M68kCodePtr-live_anchor;
        if (offset==4) hybrid_stamp(ctx,0);
        if (offset==26) hybrid_stamp(ctx,1);
        if (offset==98) {
            hybrid_stamp(ctx,4);
            hybrid_stamp(ctx,5);
        }
    }
#endif
#endif
    counted_step(ctx,op);
    struct FPSpan *s=&ctx->tc_FPBatch.span;
    uint16_t *pc=ctx->tc_M68kCodePtr;
    if (s->stage==SP_QUICK && pc==s->pc+2 &&
        (op&0xfef8)==0x5280 &&
        (s->count==1 || op==s->quick)) {
        s->quick=op;
        s->stage=SP_NEXT;
        hybrid_group(ctx,s);
        return;
    }
    if (s->stage==SP_NEXT && pc==s->pc+3 && op==0x66f8 &&
        (s->quick&0x100) && (s->count==1 || s->loop)) {
        s->stage=SP_BACK;
        return;
    }
    if (op==0xf200) {
        bool back=s->stage==SP_BACK && pc==s->pc;
        bool straight=s->stage==SP_NEXT && pc==s->pc+3 && !s->loop;
        s->stage=(back || straight) && s->count<16 ? SP_REPEAT : SP_START;
        s->loop=back;
    } else s->stage=SP_IDLE;
}

static void hybrid_record(struct TranslatorContext *ctx, unsigned ext, uint32_t *gate,
                          uint8_t status, uint8_t control)
{
    struct FPSpan *s=&ctx->tc_FPBatch.span;
    unsigned op=ext&127;
    if (!gate || (s->stage!=SP_START && s->stage!=SP_REPEAT) ||
        (op!=0x22 && op!=0x28 && op!=0x23 && op!=0x20)) {
        s->stage=SP_IDLE;
        return;
    }
    if (s->stage==SP_REPEAT && ext==s->ext && status==s->status && control==s->control)
        ++s->count;
    else
        *s=(struct FPSpan){.count=1,.ext=ext,.gate=gate,.status=status,
                           .control=control,.cc=RA_IsCCLoaded()};
    s->pc=ctx->tc_M68kCodePtr;
    s->stage=SP_QUICK;
}
#endif

#ifdef CM5_060_HYBRID
/* An adjacent arithmetic instruction replaces the move's condition
 * codes and FPIAR. Skip those writes on success. On any restart the
 * moved register is already committed and still holds the exact value. */
static void hybrid_move_restart(struct TranslatorContext *ctx, uint8_t status)
{
    struct FPBatch *p=&ctx->tc_FPBatch;
    uint8_t reg=RA_MapFPURegister(ctx,p->move_dst);
    *p->move_flags=b(p->mixed_end-p->move_flags);
    EMIT(ctx,mov_simd_to_reg(1,reg,TS_D,0),lsl64(2,1,1),
         bic_immed(status,status,8,24),bic_immed(status,status,8,8),
         lsr64(1,1,63),bfi(status,1,FPSRB_N,1),cbnz_64(2,2),
         orr_immed(status,status,1,32-FPSRB_Z),sub_immed(1,REG_PC,4),
         mov_reg_to_simd(REG_FPIAR,1));
}

/* WP170-173. Fuse short, side-effect-free register expressions. The
 * original translation stays reachable with all guest state intact.
 * Only inputs and their copies may feed a product. With exponents in
 * [-60,60] a truncated product fits the normal binary32 range or is
 * zero. Eight sums/differences cannot escape binary64 range or produce
 * subnormals, including in the error-free transforms below. */
static void expression_range(struct TranslatorContext *ctx,const uint8_t map[8],
                             unsigned live,uint32_t *retry)
{
    for (unsigned i=0;i<8;i++) if (live&(1u<<i)) {
        EMIT(ctx,mov_simd_to_reg(1,map[i],TS_D,0),lsl64(2,1,1),
             cbz_64(2,5),ubfx64(2,1,52,11),sub_immed(2,2,963),cmp_immed(2,120));
        EMIT(ctx,b_cc(A64_CC_HI,retry-ctx->tc_CodePtr));
    }
}

static void hybrid_expression(struct TranslatorContext *ctx,unsigned ext,
                              uint8_t base,uint8_t status,uint8_t control)
{
    struct FPBatch *p=&ctx->tc_FPBatch;
    __typeof__(p->expr) *e=&p->expr;
    unsigned op=ext&127;
    if (!e->gate) return;
    if (e->n==8 || base!=e->base || status!=e->status || control!=e->control ||
        (op && op!=0x27 && op!=0x22 && op!=0x28)) {
        e->gate=NULL;
        return;
    }
    e->ops[e->n++]=ext;
    if (e->n<4 || (op!=0x22 && op!=0x28)) return;
    unsigned live=0,dirty=0,computed=0,products=0;
    for (unsigned i=0;i<e->n;i++) {
        unsigned w=e->ops[i], k=w&127, d=1u<<((w>>7)&7), s=1u<<((w>>10)&7);
        if (k==0x27) {
            if ((s|d)&computed) { e->gate=NULL; return; }
            products++;
        }
        live|=(s|(k ? d : 0)) & ~dirty;
        if (k || (computed&s)) computed|=d;
        else computed&=~d;
        dirty|=d;
    }
    if (!products || __builtin_popcount(dirty)>3 ||
        ctx->tc_CodeEnd-ctx->tc_CodePtr<240) return;
    uint8_t map[8];
    for (unsigned i=0;i<8;i++) map[i]=RA_MapFPURegister(ctx,i);
#ifndef CM5_RELAXED_FP64
    uint8_t tmp[6], dst[8], used=0;
    for (unsigned i=0;i<8;i++) dst[i]=map[i];
    while (used<6) {
        uint8_t r=RA_AllocFPURegister(ctx);
        if (r==0xff) goto done;
        tmp[used++]=r;
    }
#endif
    uint32_t *skip=ctx->tc_CodePtr++, *retry=e->gate+1;
    *e->gate=b(ctx->tc_CodePtr-e->gate);
    /* Nearest, extended precision, no enabled exceptions. A single
     * shadow check also covers destinations overwritten by FMOVE. */
    EMIT(ctx,ubfx(0,control,4,12));
    EMIT(ctx,cbnz(0,retry-ctx->tc_CodePtr));
    EMIT(ctx,get_fpcr(0),ubfx(0,0,22,2));
    EMIT(ctx,cbnz(0,retry-ctx->tc_CodePtr));
    EMIT(ctx,ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPActive)));
    EMIT(ctx,cbz(0,retry-ctx->tc_CodePtr));
    EMIT(ctx,ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)),
         mov_immed_u16(2,live|dirty,0),and_reg(1,1,2,LSL,0));
    EMIT(ctx,cbnz(1,retry-ctx->tc_CodePtr));
    expression_range(ctx,map,live,retry);
#ifdef CM5_FP_LOOP_JOIN
    /* Join only a forward word FBGT with an uninterrupted fall-through.
     * Match the actual branch and PC update so instrumentation, spills
     * or a different branch policy always keep the ordinary sequence. */
    const __typeof__(p->bridge) *link=&p->bridge;
    if (link->flags && p->compare_end && e->gate-p->compare_end==2 &&
        (p->compare_end[0]==b_cc(A64_CC_GT,0) || p->compare_end[0]==b_cc(A64_CC_GT,1)) &&
        p->compare_end[1]==add_immed(REG_PC,REG_PC,12) &&
        link->base==base && link->status==status && link->control==control) {
        uint32_t *direct=ctx->tc_CodePtr++;
        *link->flags=b(ctx->tc_CodePtr-link->flags);
        /* Copy just the immediate load and FCMP. An escape or missed
         * guard resumes before the original compare with PC untouched. */
        for (unsigned i=0;i<5;i++) EMIT(ctx,link->compare[i]);
        EMIT(ctx,b_cc(A64_CC_GT,link->resume-ctx->tc_CodePtr));
        unsigned extra=(live|dirty)&~link->shadows;
        if (extra) {
            EMIT(ctx,ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)),
                 mov_immed_u16(2,extra,0),and_reg(1,1,2,LSL,0));
            EMIT(ctx,cbnz(1,link->resume-ctx->tc_CodePtr));
        }
        expression_range(ctx,map,live & ~link->known,link->resume);
        /* The second expression commits unconditionally from here.
         * It supplies final flags and FPIAR. FCMP clears exception status. */
        EMIT(ctx,bic_immed(status,status,8,8),add_immed(REG_PC,REG_PC,16));
        if (p->repeat.head && ctx->tc_M68kCodePtr-p->repeat.head==16+2*e->n &&
            !(live & (1u<<p->repeat.out[2]))) {
            p->repeat.entry=ctx->tc_CodePtr-1;
            p->repeat.tail=ctx->tc_M68kCodePtr+2;
            p->repeat.stage=0;
        }
        *direct=b(ctx->tc_CodePtr-direct);
    }
    e->live=live;
    e->dirty=dirty;
#endif
    uint8_t last=0;
#ifndef CM5_RELAXED_FP64
    uint8_t result=tmp[5], a=tmp[3], breg=tmp[4];
    unsigned assigned=0, next=0;
    EMIT(ctx,mov_immed_u16(0,0,0));
#endif
    for (unsigned i=0;i<e->n;i++) {
        unsigned w=e->ops[i], k=w&127, d=(w>>7)&7;
        uint8_t x=map[d], y=map[(w>>10)&7];
#ifndef CM5_RELAXED_FP64
        if (!(assigned&(1u<<d))) {
            assigned|=1u<<d;
            map[d]=tmp[next++];
        }
#endif
        last=map[d];
#ifdef CM5_RELAXED_FP64
        /* All exits precede this expression. Forward a copy directly
         * into the next arithmetic op, including a self-square. */
        if (!k && i+1<e->n && ((e->ops[i+1]>>7)&7)==d && (e->ops[i+1]&127)) {
            w=e->ops[++i];
            k=w&127;
            x=y;
            if (((w>>10)&7)!=d) y=map[(w>>10)&7];
        }
#endif
        if (!k) {
            EMIT(ctx,fcpyd(last,y));
        } else if (k==0x27) {
#ifdef CM5_RELAXED_FP64
            /* Skip operand truncation but keep the single result.
             * Carrying a full-width product across a trace boundary
             * can force subsequent scalar operations into software. */
            EMIT(ctx,fmuld(last,x,y),fcvtsd(last,last),fcvtds(last,last));
#else
            /* Keep the Motorola operand truncation and single rounding.
             * Only accrued INEX survives the final exact add/sub. */
            EMIT(ctx,mov_simd_to_reg(1,x,TS_D,0),and64_immed(1,1,35,35,1),
                 mov_reg_to_simd(a,TS_D,0,1),mov_simd_to_reg(1,y,TS_D,0),
                 and64_immed(1,1,35,35,1),mov_reg_to_simd(breg,TS_D,0,1));
            EMIT(ctx,fmuld(result,a,breg),fcvtsd(last,result),fcvtds(last,last),
                 fcmpd(result,last),cset(1,A64_CC_NE),orr_reg(0,0,1,LSL,3));
#endif
        } else {
#ifdef CM5_RELAXED_FP64
            /* All range and precision exits precede the first write.
             * No residual check can restart a relaxed expression. */
            EMIT(ctx,strict_op(k,last,x,y));
#else
            EMIT(ctx,strict_op(k,result,x,y));
            if (x!=y) {
                /* TwoSum: t = sum - x. The residual vanishes exactly
                 * when x - (sum - t) equals t - (+/-y). No FPSR poll. */
                EMIT(ctx,fsubd(a,result,x),fsubd(breg,result,a),fsubd(breg,x,breg),
                     k==0x22 ? fsubd(a,a,y) : faddd(a,a,y),fcmpd(a,breg));
                EMIT(ctx,b_cc(A64_CC_NE,retry-ctx->tc_CodePtr));
            }
            EMIT(ctx,fcpyd(last,result));
#endif
        }
    }
#ifndef CM5_RELAXED_FP64
    for (unsigned i=0;i<8;i++) if (dirty&(1u<<i)) EMIT(ctx,fcpyd(dst[i],map[i]));
#endif
    EMIT(ctx,add_immed(REG_PC,REG_PC,4*(e->n-1)));
#ifdef CM5_RELAXED_FP64
    e->flags=ctx->tc_CodePtr;
    e->final_dst=(ext>>7)&7;
#endif
    EMIT(ctx,mov_simd_to_reg(1,last,TS_D,0),lsl64(2,1,1));
    strict_status(ctx,status);
    EMIT(ctx,cbnz_64(2,2),orr_immed(status,status,1,32-FPSRB_Z));
#ifdef CM5_RELAXED_FP64
    e->end=ctx->tc_CodePtr;
#ifdef CM5_FP_LOOP_JOIN
    if (p->repeat.entry) p->repeat.end=e->end;
#endif
#else
    EMIT(ctx,orr_reg(status,status,0,LSL,0));
#endif
    *skip=b(ctx->tc_CodePtr-skip);
    /* A following scalar instruction must clear host flags afresh. */
    p->count=0;
    p->body=NULL;
#ifndef CM5_RELAXED_FP64
done:
    while (used) RA_FreeFPURegister(ctx,tmp[--used]);
#endif
}

/* Guarded register operations. FPValid marks a value that cannot be
 * reconstructed from D8..D15. Only read operands require a check.
 * Delay all architectural writes until the last possible retry. */
static bool hybrid_register(struct TranslatorContext *ctx,unsigned word,unsigned ext)
{
    if (word!=0xf200 || (ext&0xe000)) return false;
    unsigned op=ext&127, s=(ext>>10)&7, d=(ext>>7)&7;
    bool single=op==0x27 || op==0x24, integer=op==1 || op==3;
    if (!single && !integer && op && op!=0x18 && op!=0x1a && op!=0x3a) return false;
    uint8_t src=RA_MapFPURegister(ctx,s),dst=RA_MapFPURegister(ctx,d);
    uint8_t tmp=RA_AllocFPURegister(ctx);
    if (tmp==0xff) return false;
    uint8_t rhs=single ? RA_AllocFPURegister(ctx) : tmp;
    if (rhs==0xff) { RA_FreeFPURegister(ctx,tmp); return false; }
    uint8_t base=RA_GetCTX(ctx),status=RA_ModifyFPSR(ctx),control=RA_GetFPCR(ctx);
    unsigned valid=__builtin_offsetof(struct M68KState,FPValid);
    unsigned mask=(1u<<s)|(single ? 1u<<d : 0);
    struct FPBatch *batch=&ctx->tc_FPBatch;
    unsigned known=batch->mixed_valid;
    if (!known && (!op || op==0x27)) {
        batch->expr.gate=ctx->tc_CodePtr;
        batch->expr.n=0;
        batch->expr.base=base;
        batch->expr.control=control;
        batch->expr.status=status;
        EMIT(ctx,nop());
    }
    hybrid_expression(ctx,ext,base,status,control);
    bool copied=batch->move_flags && op==0x27;
    bool square=op==0x27 && (s==d || (copied &&
        ((s==batch->move_src && d==batch->move_dst) ||
         (d==batch->move_src && s==batch->move_dst))));
    unsigned check=mask & ~known;
    uint32_t *active=NULL;
    if (!known) {
        EMIT(ctx,ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPActive)));
        active=ctx->tc_CodePtr++;
    }
    bool one=check && !(check&(check-1));
    if (check) {
        EMIT(ctx,ldr_offset(base,1,valid));
        if (!one) EMIT(ctx,mov_immed_u16(2,check,0),and_reg(1,1,2,LSL,0));
    }
    uint32_t *skip=ctx->tc_CodePtr++;
    uint32_t *slow=ctx->tc_CodePtr;
    if (copied) hybrid_move_restart(ctx,status);
    batch->move_flags=NULL;
    EMIT(ctx,mov_immed_u16(0,1,0),
         str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)));
    EMIT_LocalExit(ctx,0);
    if (active) *active=cbz(0,slow-active);
    if (one) *skip=tbz(1,__builtin_ctz(check),ctx->tc_CodePtr-skip);
    else *skip=check ? cbz(1,ctx->tc_CodePtr-skip) : b(ctx->tc_CodePtr-skip);
    batch->mixed_valid=known|mask;
    if ((single || op==1) && !batch->mixed_nearest) {
        EMIT(ctx,ubfx(0,control,4,2));
        EMIT(ctx,cbnz(0,slow-ctx->tc_CodePtr));
    }
    if (op==0x18 || op==0x1a)
        EMIT(ctx,tbnz(control,6,slow-ctx->tc_CodePtr));
    if (single) {
        /* Truncate each operand to 24 significant bits before a single
         * rounding. Restrict exponents to [-60,60], so product/quotient
         * and nonzero inputs are always normal even under host FZ. */
        if (!batch->mixed_nearest) {
            EMIT(ctx,get_fpcr(0),ubfx(0,0,22,2));
            EMIT(ctx,cbnz(0,slow-ctx->tc_CodePtr));
            batch->mixed_nearest=1;
        }
        /* A move followed by a multiply of the two copies only
         * needs one range check, truncation and register transfer. */
        for (unsigned i=0;i<(square ? 1u : 2u);i++) {
            uint8_t out=i ? rhs : tmp;
            EMIT(ctx,mov_simd_to_reg(1,i ? src : dst,TS_D,0),
                 ubfx64(2,1,52,11),sub_immed(2,2,963));
            if (!i || op!=0x24)
                EMIT(ctx,lsl64(0,1,1),cbz_64(0,3));
            EMIT(ctx,cmp_immed(2,120));
            EMIT(ctx,b_cc(A64_CC_HI,slow-ctx->tc_CodePtr));
            EMIT(ctx,and64_immed(1,1,35,35,1),mov_reg_to_simd(out,TS_D,0,1));
            if (op==0x24) EMIT(ctx,fcvtsd(out,out));
        }
        if (op==0x27) {
            /* The product of two truncated 24-bit significands has at
             * most 48 bits. Compare the exact product with its rounded
             * value to detect INEX2 without serialising on host FPSR. */
            EMIT(ctx,fmuld(rhs,tmp,square ? tmp : rhs),fcvtsd(tmp,rhs),fcvtds(tmp,tmp),
                 fcmpd(rhs,tmp),cset(0,A64_CC_NE));
        } else {
            EMIT(ctx,msr(31,3,3,4,4,1),
                 I32(0x1e201800u | (rhs<<16) | (tmp<<5) | tmp),
                 mrs(0,3,3,4,4,1),fcvtds(tmp,tmp),ubfx(0,0,4,1));
        }
    } else {
        EMIT(ctx,mov_simd_to_reg(1,src,TS_D,0),ubfx64(2,1,52,11),
             lsl64(0,1,1),cbz_64(0,4));
        EMIT(ctx,cbz(2,slow-ctx->tc_CodePtr));
        EMIT(ctx,sub_immed(2,2,2047));
        EMIT(ctx,cbz(2,slow-ctx->tc_CodePtr));
        if (integer) {
            /* FRINTN (nearest even) or FRINTZ (toward zero). */
            EMIT(ctx,I32((op==1 ? 0x1e644000u : 0x1e65c000u) | (src<<5) | tmp),
                 fcmpd(src,tmp),cset(0,A64_CC_NE));
        } else if (op==0x18 || op==0x1a) {
            EMIT(ctx,op==0x18 ? fabsd(tmp,src) : fnegd(tmp,src));
        }
    }
    if (single || integer) {
        EMIT(ctx,cbz(0,2));
        EMIT(ctx,tbnz(control,9,slow-ctx->tc_CodePtr));
    }
    if (op!=0x3a) {
        if (!(batch->mixed_valid & (1u<<d))) {
            batch->mixed_valid|=1u<<d;
            EMIT(ctx,ldr_offset(base,2,valid),bic_immed(2,2,1,(32-d)&31),
                 str_offset(base,2,valid));
        }
        EMIT(ctx,fcpyd(dst,op ? tmp : src));
    }
    /* FMOVE and FTST still have the original source bits in X1. */
    if (!op) {
        batch->move_flags=ctx->tc_CodePtr;
        batch->move_src=s;
        batch->move_dst=d;
    }
    if (!op || op==0x3a) EMIT(ctx,lsl64(2,1,1));
    else EMIT(ctx,mov_simd_to_reg(1,tmp,TS_D,0),lsl64(2,1,1));
    EMIT(ctx,
         bic_immed(status,status,8,24),bic_immed(status,status,8,8),
         lsr64(1,1,63),bfi(status,1,FPSRB_N,1),cbnz_64(2,2),
         orr_immed(status,status,1,32-FPSRB_Z),mov_reg_to_simd(REG_FPIAR,REG_PC));
    if (single || integer)
        EMIT(ctx,orr_reg(status,status,0,LSL,9),orr_reg(status,status,0,LSL,3));
    val_FPIAR=~0u;
    if (single) RA_FreeFPURegister(ctx,rhs);
    RA_FreeFPURegister(ctx,tmp);
    /* An explicit PC update must never be skipped with the flags.
     * In that case the next opcode starts a fresh mixed sequence. */
    batch->mixed_end=ctx->tc_CodePtr;
    EMIT_AdvancePC(ctx,4);
    ctx->tc_M68kCodePtr+=2;
    return true;
}

#ifdef CM5_RELAXED_FP64
#ifdef CM5_FP_MIXED_SOURCE
/* Dn integer single-product and immediate binary32 offsets. Preserve
 * the exact prefix on a miss so the dispatcher starts at this opcode. */
static bool hybrid_mixed_source(struct TranslatorContext *ctx,unsigned word,unsigned ext)
{
    unsigned op=ext&127,d=(ext>>7)&7,raw=0;
    bool product=(word&0xfff8)==0xf200 && (ext&0xfc7f)==0x4027;
    if (!product) {
        if (word!=0xf23c || (ext&0xfc00)!=0x4400 || (op!=0x22 && op!=0x28))
            return false;
        raw=(uint32_t)cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[2])<<16;
        raw|=cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[3]);
        unsigned e=(raw>>23)&255;
        if (!e || e==255) return false;
    }
    uint8_t dst=RA_MapFPURegister(ctx,d);
    uint8_t tmp=RA_AllocFPURegister(ctx);
    if (tmp==0xff) return false;
    uint8_t rhs=RA_AllocFPURegister(ctx);
    if (rhs==0xff) { RA_FreeFPURegister(ctx,tmp); return false; }
    uint8_t src=product ? RA_MapM68kRegister(ctx,word&7) : 0;
    uint8_t base=RA_GetCTX(ctx),control=RA_GetFPCR(ctx),status=RA_ModifyFPSR(ctx);
    uint32_t *entry=ctx->tc_CodePtr++;
    uint32_t *slow=ctx->tc_CodePtr;
    EMIT(ctx,mov_immed_u16(0,1,0),
         str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)));
    EMIT_LocalExit(ctx,0);
    *entry=b(ctx->tc_CodePtr-entry);
    EMIT(ctx,ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPActive)),
         ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)),
         ubfx(2,control,4,12));
    EMIT(ctx,cbz(0,slow-ctx->tc_CodePtr));
    EMIT(ctx,tbnz(1,d,slow-ctx->tc_CodePtr));
    EMIT(ctx,cbnz(2,slow-ctx->tc_CodePtr));
    EMIT(ctx,get_fpcr(0),ubfx(0,0,22,2));
    EMIT(ctx,cbnz(0,slow-ctx->tc_CodePtr));
    /* A nonzero integer has magnitude >= 1. Multiplication by a
     * normal operand in this range stays normal in binary64. Below
     * 2^-126 an immediate offset of at least 2^-60 dominates by more
     * than 65 bits, so even extended rounding gives the offset and
     * INEX. Smaller immediates keep the previous lower bound. */
#ifdef CM5_FP64_OFFSETS
    const unsigned minimum=product || ((raw>>23)&255)>=67 ? 1023-256 : 1023-126;
#else
    const unsigned minimum=1023-60;
#endif
    EMIT(ctx,mov_simd_to_reg(1,dst,TS_D,0),lsl64(2,1,1),
         cbz_64(2,5),ubfx64(2,1,52,11),sub_immed(2,2,minimum),cmp_immed(2,1023+60-minimum));
    EMIT(ctx,b_cc(A64_CC_HI,slow-ctx->tc_CodePtr));
    if (product) {
        /* Truncate both significands to 24 bits. The 48-bit product
         * is exact in binary64, including all signed int32 inputs. */
        EMIT(ctx,and64_immed(1,1,35,35,1),mov_reg_to_simd(tmp,TS_D,0,1),
             scvtf_32toD(rhs,src),mov_simd_to_reg(1,rhs,TS_D,0),
             and64_immed(1,1,35,35,1),mov_reg_to_simd(rhs,TS_D,0,1));
#ifdef CM5_FP64_OFFSETS
        /* FSGLMUL has a 24-bit significand and an extended exponent.
         * Round the exact product to nearest-even by adding half an
         * ulp minus one plus the retained low bit. Carry into the
         * exponent is intentional. Signed zero survives the mask. */
        EMIT(ctx,fmuld(rhs,tmp,rhs),mov_simd_to_reg(1,rhs,TS_D,0),
             ubfx64(2,1,29,1),orr64_immed(0,31,28,0,1),
             add64_reg(2,2,0,LSL,0),add64_reg(2,1,2,LSL,0),
             and64_immed(2,2,35,35,1),mov_reg_to_simd(tmp,TS_D,0,2),
             fcmpd(rhs,tmp),cset(0,A64_CC_NE));
#else
        EMIT(ctx,fmuld(rhs,tmp,rhs),fcvtsd(tmp,rhs),fcvtds(tmp,tmp),
             fcmpd(rhs,tmp),cset(0,A64_CC_NE));
#endif
    } else {
        /* Normally replay inexact offsets to retain the extended bits.
         * The opt-in FP64 path accepts IXC alone and reports INEX2. */
        EMIT(ctx,mov_immed_u16(0,raw&65535,0),movk_immed_u16(0,raw>>16,1),
             mov_reg_to_simd(rhs,TS_S,0,0),fcvtds(rhs,rhs));
#ifdef CM5_FP64_OFFSETS
        /* FastTwoSum. Compare the recovered smaller operand to the
         * original. Inputs are finite and the bounds above exclude
         * overflow and underflow even in the residual. Compare biased
         * exponents with the sign bit removed. */
        if (op==0x28) EMIT(ctx,fnegd(rhs,rhs));
        EMIT(ctx,faddd(tmp,dst,rhs),ubfx64(2,1,52,11),
             cmp_immed(2,((raw>>23)&255)+896),b_cc(A64_CC_CC,4),
             fsubd(dst,tmp,dst),fcmpd(dst,rhs),b(3),
             fsubd(rhs,tmp,rhs),fcmpd(rhs,dst),cset(0,A64_CC_NE));
#else
        EMIT(ctx,msr(31,3,3,4,4,1),strict_op(op,tmp,dst,rhs),mrs(0,3,3,4,4,1));
        EMIT(ctx,cbnz(0,slow-ctx->tc_CodePtr));
#endif
    }
    EMIT(ctx,fcpyd(dst,tmp),mov_simd_to_reg(1,tmp,TS_D,0),lsl64(2,1,1),
         bic_immed(status,status,8,24),bic_immed(status,status,8,8),
         lsr64(1,1,63),bfi(status,1,FPSRB_N,1),cbnz_64(2,2),
         orr_immed(status,status,1,32-FPSRB_Z),mov_reg_to_simd(REG_FPIAR,REG_PC));
#ifndef CM5_FP64_OFFSETS
    if (product)
#endif
        EMIT(ctx,orr_reg(status,status,0,LSL,9),orr_reg(status,status,0,LSL,3));
    RA_FreeFPURegister(ctx,rhs);
    RA_FreeFPURegister(ctx,tmp);
    val_FPIAR=~0u;
    host_flags=0;
    ctx->tc_FPBatch=(struct FPBatch){0};
    EMIT_AdvancePC(ctx,product ? 4 : 8);
    ctx->tc_M68kCodePtr+=product ? 2 : 4;
    return true;
}

#endif
/* Integer and finite normal single sources need no extended unpack or memory
 * access. Do not let a software FMOVE run absorb the following arithmetic
 * group before its compare. Leave all non-default control modes alone. */
static bool hybrid_data_move(struct TranslatorContext *ctx,unsigned word,unsigned ext)
{
    if ((word&0xfff8)!=0xf200 || (ext&0xf87f)!=0x4000) return false;
    bool single=(ext&0x400)!=0;
    unsigned d=(ext>>7)&7;
    uint8_t src=RA_MapM68kRegister(ctx,word&7), dst=RA_MapFPURegister(ctx,d);
    uint8_t base=RA_GetCTX(ctx), control=RA_GetFPCR(ctx), status=RA_ModifyFPSR(ctx);
    EMIT(ctx,ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPActive)),
         ubfx(1,control,4,12));
    uint32_t *guard=ctx->tc_CodePtr;
    EMIT(ctx,nop(),nop());
    uint32_t *slow=ctx->tc_CodePtr;
    EMIT(ctx,mov_immed_u16(0,1,0),
         str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)));
    EMIT_LocalExit(ctx,0);
    guard[0]=cbz(0,slow-guard);
    guard[1]=cbz(1,ctx->tc_CodePtr-guard-1);
    unsigned valid=__builtin_offsetof(struct M68KState,FPValid);
    if (single) {
        /* Signed zero or normal only. Preserve guest exception semantics
         * for subnormals, NaNs and infinities via the dispatcher. */
        EMIT(ctx,lsl(2,src,1),cbz(2,5),lsr(1,2,24));
        EMIT(ctx,cbz(1,slow-ctx->tc_CodePtr));
        EMIT(ctx,sub_immed(1,1,255));
        EMIT(ctx,cbz(1,slow-ctx->tc_CodePtr));
        EMIT(ctx,mov_reg_to_simd(dst,TS_S,0,src),fcvtds(dst,dst));
    } else EMIT(ctx,scvtf_32toD(dst,src));
    EMIT(ctx,ldr_offset(base,2,valid),
         bic_immed(2,2,1,(32-d)&31),str_offset(base,2,valid));
    EMIT(ctx,bic_immed(status,status,8,24),bic_immed(status,status,8,8),
         lsr(1,src,31),bfi(status,1,FPSRB_N,1));
    if (single) EMIT(ctx,lsl(2,src,1));
    EMIT(ctx,cbnz(single ? 2 : src,2),
         orr_immed(status,status,1,32-FPSRB_Z),mov_reg_to_simd(REG_FPIAR,REG_PC));
    val_FPIAR=~0u;
    ctx->tc_FPBatch=(struct FPBatch){0};
    EMIT_AdvancePC(ctx,4);
    ctx->tc_M68kCodePtr+=2;
    return true;
}
#endif

/* Immediate FCMP.S can share its predecessor's expression. For a
 * register comparison, leave PC on FCMP and start a fresh translation
 * so the preceding block commits its register and status updates. */
static bool hybrid_compare(struct TranslatorContext *ctx, unsigned word, unsigned ext)
{
    if ((ext&127)!=0x38) return false;
    bool imm=word==0xf23c && (ext&0xfc00)==0x4400;
    if (!imm && (word!=0xf200 || (ext&0xe000))) return false;
#ifndef CM5_JIT_REGISTER_FCMP
    if (!imm) return false;
#endif
    unsigned raw=0, dst=(ext>>7)&7, src=(ext>>10)&7;
    if (imm) {
        raw=(uint32_t)cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[2])<<16;
        raw|=cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[3]);
        unsigned exp=(raw>>23)&255;
        if (!exp || exp==255) return false;
    }
    uint8_t left=RA_MapFPURegister(ctx,dst);
    uint8_t right=imm ? RA_AllocFPURegister(ctx) : RA_MapFPURegister(ctx,src);
    if (right==0xff) return false;
    uint8_t base=RA_GetCTX(ctx), status=RA_ModifyFPSR(ctx);
#ifdef CM5_RELAXED_FP64
    struct FPBatch *p=&ctx->tc_FPBatch;
#ifdef CM5_FP_LOOP_JOIN
    p->bridge.flags=NULL;
    p->repeat.head=NULL;
#endif
    /* Both the fused and replay paths prove that the final sum is
     * normal or signed zero. A positive normal immediate leaves no
     * exceptional compare case and equality cannot be negative. */
    if (imm && !(raw>>31) && p->mixed_valid && p->expr.end &&
        p->expr.end==p->mixed_end && p->expr.final_dst==dst) {
        *p->expr.flags=b(p->expr.end-p->expr.flags);
#ifdef CM5_FP_LOOP_JOIN
        if (ctx->tc_CodePtr==p->expr.end+1 &&
            *p->expr.end==add_immed(REG_PC,REG_PC,4) &&
            p->expr.status==status && p->expr.base==base) {
            if (hybrid_pair(p->expr.ops,p->expr.n,p->repeat.in,p->repeat.out)) {
                p->repeat.head=ctx->tc_M68kCodePtr-2*p->expr.n;
                p->repeat.constant=right;
            }
            p->bridge=(__typeof__(p->bridge)){
                .flags=p->expr.flags,.resume=p->expr.end,.compare=ctx->tc_CodePtr,
                .known=p->expr.live & ~p->expr.dirty,
                .shadows=p->expr.live | p->expr.dirty,
                .base=base,.status=status,.control=p->expr.control};
        }
#endif
        EMIT(ctx,mov_immed_u16(0,raw&65535,0),movk_immed_u16(0,raw>>16,1),
             mov_reg_to_simd(right,TS_S,0,0),fcvtds(right,right));
        EMIT(ctx,fcmpd(left,right),get_nzcv(0),lsr(0,0,30),
             bic_immed(status,status,8,24),bic_immed(status,status,8,8),
             bfi(status,0,FPSRB_Z,2),mov_reg_to_simd(REG_FPIAR,REG_PC));
    } else
#endif
    {
        unsigned mask=(1u<<dst) | (imm ? 0 : 1u<<src);
        EMIT(ctx, ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPActive)),
             ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)),
             mov_immed_u16(2,mask,0), and_reg(1,1,2,LSL,0));
        uint32_t *guard=ctx->tc_CodePtr;
        EMIT(ctx, nop(), nop());
        uint32_t *checks[2];
        unsigned n=imm ? 1 : 2;
        for (unsigned i=0;i<n;i++) {
            EMIT(ctx, mov_simd_to_reg(1,i ? right : left,TS_D,0), ubfx64(2,1,52,11));
            EMIT(ctx, lsl64(1,1,1), cbz_64(1,4)); /* Either signed zero. */
            checks[i]=ctx->tc_CodePtr;
            EMIT(ctx, nop(), sub_immed(2,2,2047), nop());
        }
        uint32_t *ok=ctx->tc_CodePtr++;
        uint32_t *slow=ctx->tc_CodePtr;
        guard[0]=cbz(0,slow-guard);
        guard[1]=cbnz(1,slow-guard-1);
        for (unsigned i=0;i<n;i++) {
            checks[i][0]=cbz(2,slow-checks[i]);
            checks[i][2]=cbz(2,slow-checks[i]-2);
        }
        EMIT(ctx, mov_immed_u16(0,1,0),
             str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)));
        EMIT_LocalExit(ctx,0);
        *ok=b(ctx->tc_CodePtr-ok);
        if (imm) {
            EMIT(ctx, mov_immed_u16(0,raw&65535,0), movk_immed_u16(0,raw>>16,1),
                 mov_reg_to_simd(right,TS_S,0,0), fcvtds(right,right));
        }
        /* Equal negative operands set both N and Z on the 060. Preserve
         * quotient and accrued exceptions. Leave NZCV live for adjacent FBcc. */
        EMIT(ctx, mov_simd_to_reg(1,left,TS_D,0), lsr64(1,1,63),
             fcmpd(left,right), cset(0,A64_CC_MI), cset(2,A64_CC_EQ),
             csel(0,1,0,A64_CC_EQ), bic_immed(status,status,8,24),
             bic_immed(status,status,8,8), bfi(status,0,FPSRB_N,1),
             bfi(status,2,FPSRB_Z,1), mov_reg_to_simd(REG_FPIAR,REG_PC));
    }
    host_flags=0;
    val_FPIAR=~0u;
    if (imm) RA_FreeFPURegister(ctx,right);
    EMIT_AdvancePC(ctx,imm ? 8 : 4);
    ctx->tc_M68kCodePtr+=imm ? 4 : 2;
    /* Only an active FP context gets past the guard. */
    ctx->tc_CheckedDFP=ctx->tc_IdleFP=1;
    ctx->tc_FPBatch.compare_end=ctx->tc_CodePtr;
    ctx->tc_FPBatch.compare_next=ctx->tc_M68kCodePtr;
    return true;
}
#endif

/* Fast register path. Keep the result in a scratch D register until
 * host flags prove no bit was lost. Neither the destination nor the
 * guest FPSR may change before falling back to the original opcode. */
static bool strict_exact(struct TranslatorContext *ctx, uint16_t ext, bool adjacent)
{
    if (ext & 0xe000) return false;
    unsigned op=ext&127;
    uint8_t dst=RA_MapFPURegister(ctx,(ext>>7)&7);
    uint8_t src=RA_MapFPURegister(ctx,(ext>>10)&7);
    uint8_t tmp=RA_AllocFPURegister(ctx);
    if (tmp==0xff) return false;
    uint32_t insn=strict_op(op,tmp,dst,src);
    if (!insn) { RA_FreeFPURegister(ctx,tmp); return false; }
    struct FPBatch *p=&ctx->tc_FPBatch;
    if (!adjacent || p->count==sizeof p->ops/sizeof p->ops[0] || (op&64)) p->count=0;
    if (!p->count) adjacent=false;
    uint8_t base=RA_GetCTX(ctx), status=RA_ModifyFPSR(ctx), control=RA_GetFPCR(ctx);
    /* Only a clean result can reach the next straight-line operation.
     * Reuse its empty host FPSR and previously checked registers. */
#ifdef CM5_060_HYBRID
    bool moved=p->move_flags && !adjacent && (op==0x22 || op==0x28) &&
               (strict_registers(ext)&(1u<<p->move_dst));
    unsigned mask=strict_registers(ext);
    if (moved) mask &= ~p->mixed_valid;
    for (unsigned i=0;i<p->count && mask;i++)
        mask &= ~strict_registers(p->ops[i]);
#endif
    uint32_t *guard=NULL;
    if (!adjacent) {
#ifdef CM5_060_HYBRID
        if (moved) {
            /* The preceding move proved FPActive and both copies.
             * Only the other operand can still have an extended shadow. */
            if (mask) EMIT(ctx,ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)));
        } else
#endif
        {
            EMIT(ctx, ldr_offset(base,0,__builtin_offsetof(struct M68KState,FPActive)),
                 ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)));
#ifdef CM5_060_HYBRID
            EMIT(ctx, mov_immed_u16(2,mask,0), and_reg(2,1,2,LSL,0));
#endif
        }
        guard=ctx->tc_CodePtr;
        EMIT(ctx, nop(), nop());
        p->first=ctx->tc_CodePtr;
        EMIT(ctx, msr(31,3,3,4,4,1));
    } else if (p->count==1) {
        p->gate=ctx->tc_CodePtr;
        EMIT(ctx, nop(), nop());
    }
#ifdef CM5_060_HYBRID
    uint32_t *later=NULL;
    if (adjacent && mask) {
        EMIT(ctx, ldr_offset(base,1,__builtin_offsetof(struct M68KState,FPValid)),
             mov_immed_u16(2,mask,0), and_reg(1,1,2,LSL,0));
        later=ctx->tc_CodePtr++;
    }
#endif
#ifdef CM5_060_HYBRID
    hybrid_record(ctx,ext,guard ? guard+2 : NULL,status,control);
#endif
    uint32_t *single=ctx->tc_CodePtr++;
    EMIT(ctx, insn, mrs(0,3,3,4,4,1),
         mov_simd_to_reg(1,tmp,TS_D,0), ubfx64(2,1,52,11));
    uint32_t *check=ctx->tc_CodePtr;
    EMIT(ctx, nop(), nop(), sub_immed(2,2,2047), nop());
    uint32_t *ok=ctx->tc_CodePtr++;
    uint32_t *slow=ctx->tc_CodePtr;
    if (guard) {
        guard[0]=cbz(0,slow-guard);
#ifdef CM5_060_HYBRID
        if (moved) {
            guard[0]=nop();
            guard[1]=mask ? tbnz(1,__builtin_ctz(mask),slow-guard-1) : nop();
        } else guard[1]=cbnz(2,slow-guard-1);
#else
        guard[1]=cbnz(1,slow-guard-1);
#endif
    }
#ifdef CM5_060_HYBRID
    if (later) *later=cbnz(1,slow-later);
    if (moved) hybrid_move_restart(ctx,status);
    p->move_flags=NULL;
#endif
    *single=(op&64) ? nop() : tbnz(control,6,slow-single);
    check[0]=cbnz(0,slow-check);
    check[1]=cbz(2,slow-check-1);
    check[3]=cbz(2,slow-check-3);
    EMIT(ctx, mov_immed_u16(0,1,0),
         str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)));
    EMIT_LocalExit(ctx,0);
#ifdef CM5_060_HYBRID
    /* A mixed trace can start with exact zeros. Accept either sign
     * after a clean add/sub only when both rounding modes are nearest.
     * Nonzero subnormals and host exceptions still take the slow exit. */
    bool mixed_sum=!adjacent && p->mixed_valid && (op==0x22 || op==0x28);
    uint32_t *zero_done=NULL;
    if (mixed_sum) {
        check[1]=cbz(2,ctx->tc_CodePtr-check-1);
        EMIT(ctx,lsl64(2,1,1));
        EMIT(ctx,cbnz_64(2,slow-ctx->tc_CodePtr));
        EMIT(ctx,ubfx(2,control,4,2));
        EMIT(ctx,cbnz(2,slow-ctx->tc_CodePtr));
        EMIT(ctx,get_fpcr(2),ubfx(2,2,22,2));
        EMIT(ctx,cbnz(2,slow-ctx->tc_CodePtr));
        EMIT(ctx,fcpyd(dst,tmp));
        strict_status(ctx,status);
        EMIT(ctx,orr_immed(status,status,1,32-FPSRB_Z));
        zero_done=ctx->tc_CodePtr++;
    }
#endif
    *ok=b(ctx->tc_CodePtr-ok);
    EMIT(ctx, fcpyd(dst,tmp));
    strict_status(ctx,status);
#ifdef CM5_060_HYBRID
    if (zero_done) *zero_done=b(ctx->tc_CodePtr-zero_done);
#endif
    val_FPIAR=~0u;
    RA_FreeFPURegister(ctx,tmp);
    if (!(op&64)) {
        p->ops[p->count++]=ext;
#ifdef CM5_060_HYBRID
        p->body=NULL;
#endif
        /* A repeated body already has a known length. Avoid emitting
         * intermediate speculative copies which will be superseded. */
#ifdef CM5_060_HYBRID
        if (p->loop.stage!=LOOP_BODY || p->count>=p->loop.count)
#endif
            strict_group(ctx,status,control,1);
    }
#ifdef CM5_060_HYBRID
    hybrid_expression(ctx,ext,base,status,control);
#endif
    EMIT_AdvancePC(ctx,4);
    ctx->tc_M68kCodePtr+=2;
    return true;
}
#endif

uint32_t EMIT_lineF(struct TranslatorContext *ctx)
{
    uint32_t insn_consumed = 1;
    uint16_t opcode = cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[0]);
#ifdef CM5_68060
    if ((opcode&0xff00)==0xf400) {
        ctx->tc_M68kCodePtr++;
        m060_emit_boundary(ctx);
        return 1;
    }
    /* Reserved coprocessor IDs and classes have no extension. Do not
     * probe the next page or check DFP before raising Line F. */
    if ((opcode<0xf200 || opcode>=0xf380) && !m060_plpa(opcode) &&
        (opcode&0xffe0)!=0xf500 && (opcode&0xffd8)!=0xf548 &&
        (opcode<0xf600 || opcode>=0xf628)) {
        ctx->tc_M68kCodePtr++;
        EMIT_FlushPC(ctx);
        EMIT_Exception(ctx, VECTOR_LINE_F, 0);
        EMIT(ctx, INSN_TO_LE(MARKER_STOP));
        return 1;
    }
#endif
    uint16_t opcode2 = cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]);

#ifdef CM5_LIVE_PROFILE
    /* Anchor at the column FMOVE. Read only within this instruction page. */
    if (opcode==0xf200 && opcode2==0x41a7 &&
        ((uintptr_t)ctx->tc_M68kCodePtr&4095)<=4084 &&
        cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[2])==0xf23c &&
        cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[3])==0x45a8 &&
        cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[4])==0x3f3e &&
        cache_read_16(ICACHE,(uintptr_t)&ctx->tc_M68kCodePtr[5])==0x5c92) {
        extern uint32_t live_anchor;
        live_anchor=(uint32_t)(uintptr_t)ctx->tc_M68kCodePtr-4;
    }
#endif
    /* Check destination coprocessor - if it is FPU go to separate function */
    if (DisableFPU == 0 && (opcode & 0x0e00) == 0x0200)
    {
#ifdef CM5_68060
#ifdef CM5_STRICT_FP
        /* End the identity block at the FP instruction. Leave PC at the
         * opcode until the transactional dispatcher commits the result.
         * Inside that dispatcher only DFP and pending traps get here. */
        if (!m060_compiling && m060_precision_op(opcode,opcode2)) {
            struct FPBatch *batch=&ctx->tc_FPBatch;
            bool adjacent=batch->exact_end==ctx->tc_CodePtr && batch->exact_next==ctx->tc_M68kCodePtr;
#ifdef CM5_060_HYBRID
            /* A successful mixed prefix leaves authoritative copies in
             * D8..D15. Never carry these proofs past an inserted callback,
             * an unrelated opcode, or a translation boundary. */
            if (batch->mixed_end!=ctx->tc_CodePtr || batch->mixed_next!=ctx->tc_M68kCodePtr) {
                batch->mixed_valid=batch->mixed_nearest=0;
                batch->expr.gate=NULL;
                batch->move_flags=NULL;
            }
#endif
            EMIT_FlushPC(ctx);
#ifdef CM5_060_HYBRID
#ifdef CM5_RELAXED_FP64
#ifdef CM5_FP_MIXED_SOURCE
            if (hybrid_mixed_source(ctx,opcode,opcode2)) return 1;
#endif
            if (hybrid_data_move(ctx,opcode,opcode2)) return 1;
#endif
#ifdef CM5_JIT_REGISTER_FCMP
            /* EMIT_FlushPC above already accounts for the prefix. No
             * instruction consumed here and no software FP request. */
            if (opcode==0xf200 && (opcode2&0xe07f)==0x38 &&
                ctx->tc_M68kCodePtr!=ctx->tc_M68kCodeStart) {
                EMIT(ctx,INSN_TO_LE(MARKER_STOP));
                return 0;
            }
#endif
            if (hybrid_compare(ctx,opcode,opcode2)) return 1;
            if (hybrid_register(ctx,opcode,opcode2)) {
                batch->mixed_next=ctx->tc_M68kCodePtr;
                return 1;
            }
#endif
            if (strict_exact(ctx,opcode2,adjacent)) {
#ifdef CM5_060_HYBRID
                batch->mixed_valid|=strict_registers(opcode2);
                batch->mixed_end=ctx->tc_CodePtr;
                batch->mixed_next=ctx->tc_M68kCodePtr;
#endif
                batch->exact_end=ctx->tc_CodePtr;
                batch->exact_next=ctx->tc_M68kCodePtr;
                return 1;
            }
            uint8_t base=RA_GetCTX(ctx);
            EMIT(ctx, mov_immed_u16(0,1,0),
                 str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)));
            ctx->tc_M68kCodePtr += M68K_GetLineFLength(ctx->tc_M68kCodePtr);
            EMIT(ctx, INSN_TO_LE(MARKER_STOP));
            return 1;
        }
#endif
        EMIT_CheckDFP(ctx, opcode);
#ifdef CM5_STRICT_FP
        /* m060_precision consumes every enabled, non-pending instance
         * before translation. Only the two cold exits above can run.
         * Do not emit an unreachable host arithmetic helper. */
        if (m060_compiling && m060_precision_op(opcode, opcode2)) {
            ctx->tc_M68kCodePtr += M68K_GetLineFLength(ctx->tc_M68kCodePtr);
            EMIT(ctx, INSN_TO_LE(MARKER_STOP));
            return 1;
        }
#endif
        enum m060_fp_action action = m060_fp_decode(opcode, opcode2);
#ifdef CM5_060_HYBRID
        /* Reuse the 040 backend only for its extra FPU instructions.
         * Native 060 operations keep the strict path above. DFP and
         * pending exceptions have already been checked. */
        if (action == FP_UNIMPLEMENTED) {
            if ((opcode & 0xffc0) == 0xf240) return EMIT_FPU(ctx);
            if (opcode==0xf200 && (opcode2 & 0xfc00)==0x5c00) {
                uint32_t consumed=EMIT_FPU(ctx);
                /* Replace the extended shadow with the 040 result. */
                uint8_t base=RA_GetCTX(ctx), tmp=RA_AllocARMRegister(ctx);
                unsigned dst=(opcode2>>7)&7;
                EMIT(ctx, ldr_offset(base,tmp,__builtin_offsetof(struct M68KState,FPValid)),
                     bic_immed(tmp,tmp,1,(32-dst)&31));
                EMIT(ctx, str_offset(base,tmp,__builtin_offsetof(struct M68KState,FPValid)));
                RA_FreeARMRegister(ctx,tmp);
                return consumed;
            }
        }
#endif
        if (action != FP_NATIVE) {
            EMIT_FlushPC(ctx);
            if (action == FP_BAD_EA)
                EMIT_Exception(ctx, 60 * 4, 0);
            else
                EMIT_FPTrap(ctx, opcode, 2);
            ctx->tc_M68kCodePtr += M68K_GetLineFLength(ctx->tc_M68kCodePtr);
            EMIT(ctx, INSN_TO_LE(MARKER_STOP));
            return 1;
        }
#endif
        return EMIT_FPU(ctx);
    }
#ifdef CM5_68060
    else if (m060_plpa(opcode) || (opcode & 0xffe0) == 0xf500)
    {
        /* Identity path. The MMU dispatcher handles translated PLPA and PFLUSH. */
        EMIT_RequireSupervisor060(ctx);
        ctx->tc_M68kCodePtr++;
        EMIT_AdvancePC(ctx, 2);
        EMIT_FlushPC(ctx);
        EMIT(ctx, INSN_TO_LE(MARKER_STOP));
        return 1;
    }
    else if ((opcode & 0xffd8) == 0xf548)
    {
        EMIT_FlushPC(ctx);
        ctx->tc_M68kCodePtr++;
        EMIT_Exception(ctx, VECTOR_ILLEGAL_INSTRUCTION, 0);
        EMIT(ctx, INSN_TO_LE(MARKER_STOP));
        return 1;
    }
#else
    /* PFLUSHA or PTEST - ignore */
    else if ((opcode & 0xffe0) == 0xf500 || (opcode & 0xffd8) == 0xf548)
    {
        EMIT(ctx, nop());
        ctx->tc_M68kCodePtr += 1;
        EMIT_AdvancePC(ctx, 2);
    }
#endif
    /* MOVE16 (Ax)+, (Ay)+ */
    else if ((opcode & 0xfff8) == 0xf620) // && (opcode2 & 0x8fff) == 0x8000) <- don't test! Real m68k ignores that bit!
    {
        uint8_t buf1 = RA_AllocARMRegister(ctx);
        uint8_t buf2 = RA_AllocARMRegister(ctx);
        uint8_t src = RA_MapM68kRegister(ctx, 8 + (opcode & 7));
        uint8_t dst = RA_MapM68kRegister(ctx, 8 + ((opcode2 >> 12) & 7));

        uint8_t aligned_src = RA_AllocARMRegister(ctx);
        uint8_t aligned_dst = RA_AllocARMRegister(ctx);

        EMIT(ctx, 
            bic_immed(aligned_src, src, 4, 0),
            bic_immed(aligned_dst, dst, 4, 0),
            ldp64(aligned_src, buf1, buf2, 0),
            add_immed(src, src, 16),
            stp64(aligned_dst, buf1, buf2, 0)
        );

        // Update dst only if it is not the same as src!
        if (dst != src) {
            EMIT(ctx, add_immed(dst, dst, 16));
        }

        RA_FreeARMRegister(ctx, aligned_src);
        RA_FreeARMRegister(ctx, aligned_dst);

        RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
        RA_SetDirtyM68kRegister(ctx, 8 + ((opcode2 >> 12) & 7));

        RA_FreeARMRegister(ctx, buf1);
        RA_FreeARMRegister(ctx, buf2);

        ctx->tc_M68kCodePtr += 2;
        insn_consumed = 1;
        EMIT_AdvancePC(ctx, 4);
    }
    /* MOVE16 other variations */
    else if ((opcode & 0xffe0) == 0xf600)
    {
        uint8_t aligned_reg = RA_AllocARMRegister(ctx);
        uint8_t aligned_mem = RA_AllocARMRegister(ctx);
        uint8_t buf1 = RA_AllocARMRegister(ctx);
        uint8_t buf2 = RA_AllocARMRegister(ctx);
        uint8_t reg = RA_MapM68kRegister(ctx, 8 + (opcode & 7));
        uint32_t mem = (cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[1]) << 16) | cache_read_16(ICACHE, (uintptr_t)&ctx->tc_M68kCodePtr[2]);

        /* Align memory pointer */
        mem &= 0xfffffff0;
        EMIT_LoadImmediate(ctx, aligned_mem, mem);

        EMIT(ctx, bic_immed(aligned_reg, reg, 4, 0));

        if (opcode & 8) {
            EMIT(ctx, ldp64(aligned_mem, buf1, buf2, 0));
            EMIT(ctx, stp64(aligned_reg, buf1, buf2, 0));
        }
        else {
            EMIT(ctx, ldp64(aligned_reg, buf1, buf2, 0));
            EMIT(ctx, stp64(aligned_mem, buf1, buf2, 0));
        }

        if (!(opcode & 0x10))
        {
            EMIT(ctx, add_immed(reg, reg, 16));
            RA_SetDirtyM68kRegister(ctx, 8 + (opcode & 7));
        }

        RA_FreeARMRegister(ctx, aligned_reg);
        RA_FreeARMRegister(ctx, aligned_mem);
        RA_FreeARMRegister(ctx, buf1);
        RA_FreeARMRegister(ctx, buf2);

        ctx->tc_M68kCodePtr += 3;
        insn_consumed = 1;
        EMIT_AdvancePC(ctx, 6);
    }
    /* CACHE DMA RANGE: održavanje data cachea nad [An, An+Dn) u jednom prolazu,
     * korakom stvarne veličine cache linea i zatvoreno jednim završnim DSB-om.
     * Bez početne barijere: ARMv8 poreda DC-by-VA operaciju programskim redom prema
     * ranijim loadovima/storeovima u Normal cacheable memoriju unutar istog retka
     * (ARM ARM, "Ordering and completion of data and instruction cache
     * instructions"), što su upravo storeovi koje ovaj raspon održava — ista
     * logika kao Linux arm64 dcache_by_line_op. Naslijeđeni CINV/CPUSH
     * handleri ispod zadržavaju svoj početni dsb.
     *
     * Kodiranje: SCOPE (4:3) je 00, rezervirano i nedopušteno na stvarnom 68040.
     *   Operacijska riječ  1111 0100 CC P 00 nnn
     *     CC  (7:6) cache polje, mora biti 01 (data). 00/10/11 s ovim scopeom
     *               ne dosežu nijedan handler i uzimaju Line-F vektor
     *     P   (5)   0 = CINV  -> invalidiraj        (dc ivac)
     *               1 = CPUSH -> očisti+invalidiraj (dc civac), ili s N postavljenim
     *                            samo očisti, linija ostaje valjana (dc cvac)
     *     nnn (2:0) An = bazna adresa
     *   Riječ ekstenzije  0 ddd s N S 000000000
     *     ddd (14:12) Dn = duljina u bajtovima
     *     s   (11)    0 = word duljina, 1 = long duljina
     *     N   (10)    no-invalidate (smisleno samo s CPUSH)
     *     S   (9)     no-sync: potisni završni DSB. Grupiraj izdavanjem N
     *                 raspona sa S postavljenim, zatim zatvori jednom non-S operacijom ili
     *                 m68k NOP-om (goli dsb sy). Raspon nulte duljine ne emitira
     *                 baš ništa, pa nikad ne djeluje kao barijera.
     *
     * CINV je oštra primitiva: na EL1 sam s HCR_EL2.VM == 0, pa 
     * dc ivac doista odbacuje. Petlja održava cijele linije, pa pozivatelj
     * mora posjedovati svaku liniju koju raspon dotiče — djelomična završna linija gubi sve što
     * je susjed tamo zaprljao. Pozivatelji koji to ne mogu obećati moraju prvo
     * očistiti dvije završne linije, što radi 68040.libraryin CachePostDMA.
     *
     * Samo data cache, prevedeni kod je netaknut, pa se prijevod nastavlja. */
    else if ((opcode & 0xff00) == 0xf400 && (opcode & 0x0018) == 0 && (opcode & 0x00c0) == 0x40)
    {
        extern int dcache_mask_bits;
        uint8_t reg_An = RA_MapM68kRegister(ctx, 8 + (opcode & 7));
        uint8_t reg_len = RA_MapM68kRegister(ctx, (opcode2 >> 12) & 7);  /* Dn = duljina */
        uint8_t base = RA_AllocARMRegister(ctx);
        uint8_t end = RA_AllocARMRegister(ctx);
        uint8_t len = reg_len;
        int no_sync = (opcode2 & 0x0200) != 0;  /* S: pozivatelj grupira, sam zatvara barijeru */

        /* word duljina: koristi samo donjih 16 bitova bez klobberanja Dn */
        if (!(opcode2 & 0x0800)) {
            len = RA_AllocARMRegister(ctx);
            EMIT(ctx, uxth(len, reg_len));
        }

        /* raspon nulte duljine ne održava nijednu liniju (cbz preskače sve ispod) */
        EMIT(ctx, cbz(len, no_sync ? 7 : 8));
        EMIT(ctx,
            add_reg(end, reg_An, len, LSL, 0),              /* end  = An + len       */
            bic_immed(base, reg_An, dcache_mask_bits, 0));  /* base = An & ~(line-1)  */
        if (!(opcode & 0x20))                               /* CINV  -> invalidiraj  */
            EMIT(ctx, dc_ivac(base));
        else if (opcode2 & 0x0400)                          /* CPUSH+NI -> očisti    */
            EMIT(ctx, dc_cvac(base));
        else                                                /* CPUSH -> očisti+inval */
            EMIT(ctx, dc_civac(base));
        EMIT(ctx,
            add_immed(base, base, 1 << dcache_mask_bits),   /* base += veličina linije */
            cmp_reg(base, end, LSL, 0),
            b_cc(A64_CC_CC, -3));                           /* petlja dok je base < end */
        if (!no_sync)
            EMIT(ctx, dsb_sy());                            /* vidljivo DMA masteru   */

        if (len != reg_len)
            RA_FreeARMRegister(ctx, len);
        RA_FreeARMRegister(ctx, base);
        RA_FreeARMRegister(ctx, end);

        ctx->tc_M68kCodePtr += 2;
        insn_consumed = 1;
        EMIT_AdvancePC(ctx, 4);
    }
    /* CINV */
    else if ((opcode & 0xff20) == 0xf400 && (opcode & 0x0018) != 0)
    {
        extern int dcache_mask_bits;
        uint8_t tmp = 0xff;
        uint8_t tmp2 = 0xff;
        uint8_t reg_An = RA_MapM68kRegister(ctx, 8 + (opcode & 7));

#ifdef CM5_68060
        EMIT_RequireSupervisor060(ctx);
#else
        EMIT_FlushPC(ctx);
#endif

        /* Invalidating data cache? */
        if (opcode & 0x40) {
            /* Get the scope */
            switch (opcode & 0x18) {
                case 0x08:  /* Line */
                    tmp = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        dsb_sy(),
                        bic_immed(tmp, reg_An, dcache_mask_bits, 0),
                        dc_ivac(tmp),
                        dsb_sy()
                    );
                    RA_FreeARMRegister(ctx, tmp);
                    break;
                case 0x10:  /* Page */
                    tmp = RA_AllocARMRegister(ctx);
                    tmp2 = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        dsb_sy(),
                        bic_immed(tmp, reg_An, 12, 0),
                        mov_immed_u16(tmp2, 1 << (12 - dcache_mask_bits), 0),
                        dc_ivac(tmp),
                        add_immed(tmp, tmp, 1 << dcache_mask_bits),
                        subs_immed(tmp2, tmp2, 1),
                        b_cc(A64_CC_NE, -3),
                        dsb_sy()
                    );
                    RA_FreeARMRegister(ctx, tmp);
                    RA_FreeARMRegister(ctx, tmp2);
                    break;
                case 0x18:  /* All */
                    {
                        union {
                            uint64_t u64;
                            uint16_t u16[4];
                        } u;

                        u.u64 = (uintptr_t)invalidate_entire_dcache;

                        EMIT(ctx, 
                            stp64_preindex(31, 0, 30, -16),
                            mov64_immed_u16(0, u.u16[3], 0),
                            movk64_immed_u16(0, u.u16[2], 1),
                            movk64_immed_u16(0, u.u16[1], 2),
                            movk64_immed_u16(0, u.u16[0], 3),
                            blr(0),
                            ldp64_postindex(31, 0, 30, 16)
                        );
                    }
                    break;
            }
        }
        /* Invalidating instruction cache? */
        if (opcode & 0x80) {
            int8_t off = 0;
            EMIT_GetOffsetPC(ctx, &off);

            union {
                uint64_t u64;
                uint16_t u16[4];
            } u;
            u.u64 = (uintptr_t)trampoline_icache_invalidate;

            EMIT(ctx, stp64_preindex(31, 0, 1, -176));
            for (int i=2; i < 20; i+=2)
                EMIT(ctx, stp64(31, i, i + 1, i * 8));
            EMIT(ctx, stp64(31, 29, 30, 160));
            if ((opcode & 0x18) == 0x08 || (opcode & 0x18) == 0x10)
            {
                uint8_t tmp = RA_MapM68kRegister(ctx, 8 + (opcode & 7));
                EMIT(ctx, mov_reg(0, tmp));
            }
            if (off >= 0)
                EMIT(ctx, add_immed(1, REG_PC, off));
            else
                EMIT(ctx, sub_immed(1, REG_PC, -off));

            EMIT(ctx, 
                mov64_immed_u16(3, u.u16[3], 0),
                movk64_immed_u16(3, u.u16[2], 1),
                movk64_immed_u16(3, u.u16[1], 2),
                movk64_immed_u16(3, u.u16[0], 3),
                adr(2, 4*2),
                br(3)
            );

            for (int i=2; i < 20; i+=2)
                EMIT(ctx, ldp64(31, i, i + 1, i * 8));
            EMIT(ctx, 
                ldp64(31, 29, 30, 160),
                ldp64_postindex(31, 0, 1, 176)
            );
        }

        ctx->tc_M68kCodePtr++;
        insn_consumed = 1;

        EMIT(ctx, add_immed(REG_PC, REG_PC, 2));

        /* Cache flushing is context synchronizing. Stop translating code here */
        EMIT(ctx, 
            INSN_TO_LE(0xffffffff),
            INSN_TO_LE(0xfffffff0)
        );
    }
    /* CPUSH */
    else if ((opcode & 0xff20) == 0xf420 && (opcode & 0x0018) != 0)
    {
        extern int dcache_mask_bits;
        uint8_t tmp = 0xff;
        uint8_t tmp2 = 0xff;
        uint8_t reg_An = RA_MapM68kRegister(ctx, 8 + (opcode & 7));

#ifdef CM5_68060
        EMIT_RequireSupervisor060(ctx);
#else
        EMIT_FlushPC(ctx);
#endif

        /* Flush data cache? */
        if (opcode & 0x40) {
            /* Get the scope */
            switch (opcode & 0x18) {
                case 0x08:  /* Line */
                    tmp = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        dsb_sy(),
                        bic_immed(tmp, reg_An, dcache_mask_bits, 0),
                        dc_civac(tmp),
                        dsb_sy()
                    );
                    RA_FreeARMRegister(ctx, tmp);
                    break;
                case 0x10:  /* Page */
                    tmp = RA_AllocARMRegister(ctx);
                    tmp2 = RA_AllocARMRegister(ctx);
                    EMIT(ctx, 
                        dsb_sy(),
                        bic_immed(tmp, reg_An, 12, 0),
                        mov_immed_u16(tmp2, 1 << (12 - dcache_mask_bits), 0),
                        dc_civac(tmp),
                        add_immed(tmp, tmp, 1 << dcache_mask_bits),
                        subs_immed(tmp2, tmp2, 1),
                        b_cc(A64_CC_NE, -3),
                        dsb_sy()
                    );
                    RA_FreeARMRegister(ctx, tmp);
                    RA_FreeARMRegister(ctx, tmp2);
                    break;
                case 0x18:  /* All */
                    {
                        union {
                            uint64_t u64;
                            uint16_t u16[4];
                        } u;

                        u.u64 = (uintptr_t)clear_entire_dcache;

                        EMIT(ctx, 
                            stp64_preindex(31, 0, 30, -16),
                            mov64_immed_u16(0, u.u16[3], 0),
                            movk64_immed_u16(0, u.u16[2], 1),
                            movk64_immed_u16(0, u.u16[1], 2),
                            movk64_immed_u16(0, u.u16[0], 3),
                            blr(0),
                            ldp64_postindex(31, 0, 30, 16)
                        );
                    }
                    break;
            }
        }
        /* Invalidating instruction cache? */
        if (opcode & 0x80) {
            int8_t off = 0;
            EMIT_GetOffsetPC(ctx, &off);

            union {
                uint64_t u64;
                uint16_t u16[4];
            } u;
            u.u64 = (uintptr_t)trampoline_icache_invalidate;

            EMIT(ctx, stp64_preindex(31, 0, 1, -176));
            for (int i=2; i < 20; i+=2)
                EMIT(ctx, stp64(31, i, i + 1, i * 8));
            EMIT(ctx, stp64(31, 29, 30, 160));
            if ((opcode & 0x18) == 0x08 || (opcode & 0x18) == 0x10)
            {
                uint8_t tmp = RA_MapM68kRegister(ctx, 8 + (opcode & 7));
                EMIT(ctx, mov_reg(0, tmp));
            }
            if (off >= 0)
                EMIT(ctx, add_immed(1, REG_PC, off));
            else
                EMIT(ctx, sub_immed(1, REG_PC, -off));

            EMIT(ctx, 
                mov64_immed_u16(3, u.u16[3], 0),
                movk64_immed_u16(3, u.u16[2], 1),
                movk64_immed_u16(3, u.u16[1], 2),
                movk64_immed_u16(3, u.u16[0], 3),
                adr(2, 4*2),
                br(3)
            );

            for (int i=2; i < 20; i+=2)
                EMIT(ctx, ldp64(31, i, i + 1, i * 8));
            
            EMIT(ctx, 
                ldp64(31, 29, 30, 160),
                ldp64_postindex(31, 0, 1, 176)
            );
        }

        ctx->tc_M68kCodePtr++;
        insn_consumed = 1;

        EMIT(ctx, add_immed(REG_PC, REG_PC, 2));

        /* Cache is context synchronizing. Break up here! */
        EMIT(ctx, 
            INSN_TO_LE(0xffffffff),
            INSN_TO_LE(0xfffffff0)
        );
    }
    else
    {
        EMIT_FlushPC(ctx);
        
        extern int debug_not_implemented;
        if (debug_not_implemented)
        {
            EMIT_InjectDebugString(ctx, "[JIT] opcode %04x at %08x not implemented\n", opcode, ctx->tc_M68kCodePtr - 1);
            EMIT(ctx, 
                svc(0x100),
                svc(0x101),
                svc(0x103),
                (uint32_t)(uintptr_t)(ctx->tc_M68kCodePtr - 8),
                48
            );
        }

        EMIT_Exception(ctx, VECTOR_LINE_F, 0);
        EMIT(ctx, INSN_TO_LE(0xffffffff));
    }

    return insn_consumed;
}
