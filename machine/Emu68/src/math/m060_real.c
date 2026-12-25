/* SPDX-License-Identifier: MPL-2.0
 * MC68060UM section 6. Keep the leading bit at 126, leaving a carry
 * bit above and at least 63 guard bits below the extended significand.
 * Bit zero also records any nonzero remainder. No host long double ABI. */
#include "m060_real.h"
#include "m060_extended.h"

typedef struct m060_real Real;
typedef struct m060_result_fp Result;
typedef __uint128_t Wide;
#define J (UINT64_C(1)<<63)
#define Q (J>>1)
#define TOP ((Wide)1<<126)
enum { BIAS=16383, SIGN=32768, INF=32767 };

static int exponent(Real a) { return (a.se & INF)-BIAS; }
static bool special(Real a) { return (a.se & INF)==INF; }
static bool nanval(Real a) { return special(a) && (a.sig & ~J); }
static bool snan(Real a) { return nanval(a) && !(a.sig & Q); }
static bool zero(Real a) { return !special(a) && !a.sig; }
bool m060_unsupported(Real a)
{
    return !special(a) && !(a.sig & J) && (a.sig || (a.se & INF));
}

Real m060_unpack(uint64_t raw, unsigned width)
{
    Real a;
    if (width==64) {
        m060_store_ext(raw, &a.se, &a.sig);
    } else {
        unsigned e = (raw>>23)&255;
        uint64_t f = raw & 0x7fffff;
        a.se = (raw>>16)&SIGN;
        a.sig = f<<40;
        if (e==255) {
            a.se |= INF;
            if (f) a.sig |= J;
        } else if (e) {
            a.se |= BIAS+e-127;
            a.sig |= J;
        } else if (f) {
            unsigned n = __builtin_clzll(a.sig);
            a.sig <<= n;
            a.se |= BIAS-126-n;
        }
    }
    return a;
}

/* Caller has rounded to the destination format. */
uint64_t m060_pack(Real a, unsigned width)
{
    if (width==64) return m060_load_ext(a.se, a.sig, 0);
    unsigned raw = (unsigned)(a.se & SIGN)<<16;
    if (special(a))
        return raw | 0x7f800000 | ((a.sig & ~J)>>40) | (nanval(a) && !(a.sig<<1>>41));
    if (!a.sig) return raw;
    int e = exponent(a);
    if (e>127) return raw | 0x7f800000;
    if (e < -149) return raw;
    if (e < -126) return raw | (a.sig >> (40-126-e));
    return raw | ((unsigned)(e+127)<<23) | ((a.sig & ~J)>>40);
}

static Wide jam(Wide x, unsigned n)
{
    if (!n) return x;
    if (n>=128) return x!=0;
    return (x>>n) | ((x<<(128-n))!=0);
}

static bool increment(unsigned mode, unsigned sign, unsigned odd, bool guard, bool sticky)
{
    if (!mode) return guard && (sticky || odd);
    return (guard || sticky) && mode==(sign ? 2u : 3u);
}

static uint64_t rounded(Wide n, int *exp, unsigned bits, unsigned mode, unsigned sign, unsigned *status)
{
    unsigned shift = 127-bits;
    uint64_t q = n>>shift;
    Wide half = (Wide)1<<(shift-1);
    bool guard = (n & half)!=0, sticky = (n & (half-1))!=0;
    if (guard || sticky) *status |= X_INEX;
    if (increment(mode, sign, q&1, guard, sticky)) {
        ++q;
        if (!q || (bits<64 && q>>bits)) {
            ++*exp;
            return J;
        }
    }
    return q<<(64-bits);
}

static unsigned classify(Real a)
{
    unsigned flags = a.se & SIGN ? X_N : 0;
    if (special(a)) return flags | (nanval(a) ? X_NAN : X_I);
    return flags | (zero(a) ? X_Z : 0);
}

static Result result(Real a, Real operand, unsigned status, unsigned control)
{
    unsigned enabled = status & control;
#ifdef HOST_FAST_FPU
    unsigned range = enabled;
#else
    unsigned range = status;
#endif
    unsigned vector = status & X_UNSUP ? 55 : enabled & X_SNAN ? 54 :
        enabled & X_OPERR ? 52 : range & X_OVFL ? 53 : range & X_UNFL ? 51 :
        enabled & X_DZ ? 50 : enabled & X_INEX ? 49 : 0;
    unsigned accrued = (status & (X_SNAN|X_OPERR) ? 128 : 0) |
        (status & X_OVFL ? 64 : 0) | ((status & (X_UNFL|X_INEX))==(X_UNFL|X_INEX) ? 32 : 0) |
        (status & X_DZ ? 16 : 0) | (status & (X_INEX|X_OVFL) ? 8 : 0);
    return (Result){a, operand, classify(a) | (status & 0xff00) | accrued, vector};
}

/* M68000PRM FSGLDIV/FSGLMUL use single significands but retain the
 * extended exponent range. Keep this independent of the FPCR field. */
enum { SGL_EXT_EXP = 4 };

static Result finish(Wide n, int exp, unsigned sign, unsigned precision, unsigned control, Real src)
{
    if (!n) return result((Real){0,sign}, src, 0, control);
    if (n>>127) { n=jam(n,1); ++exp; }
    if (!(n & TOP)) {
        unsigned shift = n>>64 ? __builtin_clzll(n>>64)-1 : 63+__builtin_clzll(n);
        n <<= shift;
        exp -= shift;
    }
#ifdef HOST_FAST_FPU
    if (precision==0 || precision==3) precision=2;
#endif
    unsigned bits = (precision==1 || precision==SGL_EXT_EXP) ? 24 : precision==2 ? 53 : 64;
    int min = precision==1 ? -126 : bits==53 ? -1022 : -BIAS;
    int max = precision==1 ? 127 : bits==53 ? 1023 : BIAS;
#ifdef HOST_FAST_FPU
    if (precision==SGL_EXT_EXP) { min=-1022; max=1023; }
#endif
    unsigned mode = (control>>4)&3, status=0;
    int original=exp;
    uint64_t sig = rounded(n, &exp, bits, mode, sign, &status);
    if (original<min || exp>max) {
        bool tiny = original<min;
        unsigned unused=0;
        uint64_t mid = rounded(n, &original, 64, mode, sign, &unused);
        /* Range handlers need the intermediate before target narrowing.
         * Wrap the exponent by 0x6000 for the 060 exception operand. */
        Real operand = {mid, sign | ((original+BIAS+(tiny ? 0x6000 : -0x6000)) & INF)};
        status |= tiny ? X_UNFL : X_OVFL;
#ifdef HOST_FAST_FPU
        /* Fast has no software range handler. Flush subnormals after
         * rounding and honour enabled range exceptions. */
        if (tiny && exp<min) status |= X_INEX;
        bool saturate = mode && mode!=(sign ? 2u : 3u);
        Real limit = saturate ? (Real){UINT64_MAX<<(64-bits),sign|(max+BIAS)}
                              : (Real){0,sign|INF};
        Real value = tiny ? (exp<min ? (Real){0,sign} : (Real){sig,sign|(exp+BIAS)}) : limit;
        if (!tiny) status |= X_INEX;
        return result(value,operand,status,control);
#else
        return result((Real){sig, sign | ((exp+BIAS)&INF)}, operand, status, control);
#endif
    }
    return result((Real){sig, sign | (exp+BIAS)}, src, status, control);
}

/* One quotient bit per iteration, including a guard digit. */
static Wide quotient(uint64_t a, uint64_t b, int *exp)
{
    Wide rem=a, q=0;
    if (a<b) { rem <<= 1; --*exp; }
    for (unsigned i=0; i<65; ++i) {
        q <<= 1;
        if (rem>=b) { rem-=b; ++q; }
        rem <<= 1;
    }
    return (q<<62) | (rem!=0);
}

static Wide root(uint64_t a, int *exp)
{
    Wide rad = (Wide)a << (63+(*exp & 1));
    *exp = (*exp-(*exp & 1))/2;
    Wide rem=0, q=0;
    for (unsigned i=0; i<65; ++i) {
        rem = (rem<<2) | (rad>>126);
        rad <<= 2;
        Wide trial = (q<<2) | 1;
        q <<= 1;
        if (rem>=trial) { rem-=trial; ++q; }
    }
    return (q<<62) | (rem!=0);
}

static Real integral(Real a, unsigned mode, unsigned *status)
{
    int exp = exponent(a);
    if (special(a) || !a.sig || exp>=63) return a;
    unsigned shift = exp<0 ? 64 : 63-exp;
    uint64_t q = shift==64 ? 0 : a.sig>>shift;
    uint64_t half = (uint64_t)1<<(shift-1);
    bool guard = exp>=-1 && (a.sig & half), sticky = exp<-1 || (a.sig & (half-1));
    if (guard || sticky) *status |= X_INEX;
    q += increment(mode, a.se & SIGN, q&1, guard, sticky);
    if (!q) return (Real){0,a.se & SIGN};
    unsigned n = __builtin_clzll(q);
    return (Real){q<<n, (a.se & SIGN) | (BIAS+63-n)};
}

Result m060_integer(Real a, unsigned width, unsigned control)
{
    unsigned status=0;
    Real r = integral(a, (control>>4)&3, &status);
    uint64_t limit = (uint64_t)1<<(width-1), out=0;
    bool neg = a.se & SIGN;
    if (nanval(a)) {
        out = (a.sig|Q)>>(64-width);
        status = X_OPERR | (snan(a) ? X_SNAN : 0);
    } else if (exponent(r)>=(int)width-1 && !(neg && exponent(r)==(int)width-1 && r.sig==J)) {
        out = neg ? limit : limit-1;
        status = X_OPERR;
    } else if (r.sig) {
        out = r.sig>>(63-exponent(r));
        if (neg) out = -out;
    }
    Result v = result(r, a, status, control);
    v.value.sig = out & (2*limit-1);
    return v;
}

/* Use the host for clean, exact binary64 operations when both operands
 * fit. Any lost bit, exponent exception or cancellation falls through
 * to the integer path. Restore the host sticky flags on both paths. */
#if defined(__aarch64__) && !defined(M060_INTEGER_ONLY)
static bool exact_arm(unsigned op, Real a, Real b, Real *out)
{
    if ((a.sig|b.sig)&2047 || exponent(a)<-1022 || exponent(a)>1023 ||
        exponent(b)<-1022 || exponent(b)>1023) return false;
    uint64_t x = m060_pack(a,64), y = m060_pack(b,64), z, old, flags;
#define TRY_ARM(insn) __asm__ volatile( \
        "mrs %0, fpsr; msr fpsr, xzr; fmov d0, %3; fmov d1, %4; " \
        insn "; fmov %1, d0; mrs %2, fpsr; msr fpsr, %0" \
        : "=&r"(old), "=&r"(z), "=&r"(flags) : "r"(x), "r"(y) : "v0", "v1")
    switch (op) {
        case 0x22: TRY_ARM("fadd d0, d0, d1"); break;
        case 0x28: TRY_ARM("fsub d0, d0, d1"); break;
        case 0x23: TRY_ARM("fmul d0, d0, d1"); break;
        case 0x20: TRY_ARM("fdiv d0, d0, d1"); break;
        case 4: TRY_ARM("fsqrt d0, d1"); break;
        default: return false;
    }
#undef TRY_ARM
    if (flags || !((z>>52)&2047)) return false;
    *out = m060_unpack(z,64);
    return true;
}
#endif

Result m060_calculate(unsigned op, unsigned control, Real dst, Real src)
{
    unsigned precision = (control>>6)&3;
    if (op & 64) {
        precision = op&4 ? 2 : 1;
        op &= ~0x44u;
        if (op==1) op=4; /* F[S,D]SQRT */
    } else if (!op) precision=0; /* plain FMOVE does not narrow */
    bool binary = op==0x20 || op==0x22 || op==0x23 || op==0x28 ||
                  op==0x24 || op==0x27 || op==0x38;
    Real a = binary ? dst : src, b=src;
    unsigned mode=(control>>4)&3, status=0;
    Real inf={0,INF}, invalid={UINT64_MAX,INF};
    if (m060_unsupported(a) || m060_unsupported(b))
        return result(dst,src,X_UNSUP,control);
    if (nanval(a) || nanval(b)) {
        Real q = nanval(a) ? a : b;
        q.sig |= Q;
        if (op==0x18) q.se &= INF;
        if (op==0x1a) q.se ^= SIGN;
        return result(q,src,snan(a)||snan(b) ? X_SNAN : 0,control);
    }
    if (op==1 || op==3) {
        Real r=integral(b,op==3 ? 1 : mode,&status);
        return result(r,src,status,control);
    }
    if (op==0x3a) return result(src,src,0,control);
    if (op==0x18) b.se &= INF;
    if (op==0x1a) b.se ^= SIGN;
    if (op==0x38) {
        /* The explicit integer bit is immaterial for infinity. NaNs
         * have already been handled above (MC68060UM table 6-6). */
        bool equal = (zero(a)&&zero(b)) ||
                     (a.se==b.se && (special(a) || a.sig==b.sig));
        bool less = a.se & SIGN ? b.se & SIGN ? a.se>b.se || (a.se==b.se && a.sig>b.sig) : true :
                              !(b.se & SIGN) && (a.se<b.se || (a.se==b.se && a.sig<b.sig));
        Result r=result(a,src,0,control);
        r.flags = equal ? X_Z | (a.se & SIGN ? X_N : 0) : less ? X_N : 0;
        return r;
    }
    unsigned sign=(a.se^b.se)&SIGN;
    int ea=exponent(a), eb=exponent(b);
#if defined(__aarch64__) && !defined(M060_INTEGER_ONLY)
    Real fast;
    if (precision!=1 && exact_arm(op,a,b,&fast))
        return result(fast,src,0,control);
#endif
    if (op==4) {
        if (zero(b)) return result(b,src,0,control);
        if (b.se & SIGN) return result(invalid,src,X_OPERR,control);
        if (special(b)) return result(inf,src,0,control);
        Wide n=root(b.sig,&eb);
        return finish(n,eb,0,precision,control,src);
    }
    if (!binary) {
        if (special(b)) return result(b,src,0,control);
        return finish((Wide)b.sig<<63,eb,b.se&SIGN,precision,control,src);
    }
    if (op==0x22 || op==0x28) {
        if (op==0x28) b.se ^= SIGN;
        if (special(a) || special(b)) {
            if (special(a) && special(b) && a.se!=b.se) return result(invalid,src,X_OPERR,control);
            return result(special(a)?a:b,src,0,control);
        }
        if (ea<eb || (ea==eb && a.sig<b.sig)) {
            Real t=a; a=b; b=t;
            int tmp=ea; ea=eb; eb=tmp;
        }
        Wide x=(Wide)a.sig<<63, y=jam((Wide)b.sig<<63,ea-eb);
        bool sub = (a.se^b.se)&SIGN;
        unsigned negative = sub && x==y ? (mode==2 ? SIGN : 0) : a.se&SIGN;
        return finish(sub ? x-y : x+y,ea,negative,precision,control,src);
    }
    if (op==0x24 || op==0x27) {
        a.sig &= UINT64_MAX<<40;
        b.sig &= UINT64_MAX<<40;
        precision=SGL_EXT_EXP;
    }
    inf.se |= sign;
    Real z={0,sign};
    if (op==0x23 || op==0x27) {
        if ((zero(a)&&special(b)) || (special(a)&&zero(b))) return result(invalid,src,X_OPERR,control);
        if (special(a)||special(b)) return result(inf,src,0,control);
        return finish((Wide)a.sig*b.sig,ea+eb,sign,precision,control,src);
    }
    if ((zero(a)&&zero(b)) || (special(a)&&special(b))) return result(invalid,src,X_OPERR,control);
    if (special(a)) return result(inf,src,0,control);
    if (zero(b)) return result(inf,src,X_DZ,control);
    if (zero(a)||special(b)) return result(z,src,0,control);
    int exp=ea-eb;
    Wide n=quotient(a.sig,b.sig,&exp);
    return finish(n,exp,sign,precision,control,src);
}
