/* SPDX-License-Identifier: MPL-2.0
 * Independent numerical oracle. MPFR never enters the kernel build. */
#include "m060_real.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <mpfr.h>

typedef struct m060_real Real;
static uint64_t seed = 68060;
static uint64_t next_value(void)
{
    seed ^= seed<<13;
    seed ^= seed>>7;
    seed ^= seed<<17;
    return seed;
}

static void set_real(mpfr_t x, Real a)
{
    mpfr_set_uj_2exp(x, a.sig, (a.se & 32767)-16383-63, MPFR_RNDN);
    if (a.se & 32768) mpfr_neg(x,x,MPFR_RNDN);
}

static int reference(unsigned op,mpfr_t z,mpfr_t x,mpfr_t y,mpfr_rnd_t rnd)
{
    int inex;
    switch (op) {
        case 0x22: inex=mpfr_add(z,x,y,rnd); break;
        case 0x28: inex=mpfr_sub(z,x,y,rnd); break;
        case 0x27: case 0x23: inex=mpfr_mul(z,x,y,rnd); break;
        case 0x24: case 0x20: inex=mpfr_div(z,x,y,rnd); break;
        case 4: inex=mpfr_sqrt(z,y,rnd); break;
        case 1: case 3: inex=mpfr_rint(z,y,op==3 ? MPFR_RNDZ : rnd); break;
        case 0x18: inex=mpfr_abs(z,y,rnd); break;
        case 0x1a: inex=mpfr_neg(z,y,rnd); break;
        default: inex=mpfr_set(z,y,rnd); break;
    }
    return inex;
}

#include "real-edges.h"
int main(void)
{
    unsigned ops[] = {0x22,0x28,0x23,0x20,4,0,0x18,0x1a,1,3,0x24,0x27};
    mpfr_rnd_t modes[] = {MPFR_RNDN,MPFR_RNDZ,MPFR_RNDD,MPFR_RNDU};
    unsigned widths[]={64,24,53}, total=0, overrides=0, range=0;
    /* FS/FD encodings keyed by the ordinary operation above. */
    const unsigned narrow[]={0x62,0x68,0x63,0x60,0x41,0x40,0x58,0x5a};
    mpfr_t x,y,z;
    mpfr_inits2(64,x,y,z,(mpfr_ptr)0);
    edges(x,y,z,modes);
    for (unsigned i=0; i<16384; ++i) {
        uint64_t j=UINT64_C(1)<<63;
        Real a={next_value()|j, next_value()%800+15983};
        Real b={next_value()|j, next_value()%800+15983};
        /* Include large exponent gaps. Keep products and quotients
         * within extended range so MPFR can check the unwrapped value. */
        if (i>=4096) {
            a.se=8383+next_value()%16000;
            b.se=8383+next_value()%16000;
        }
        if (i>=8192) {
            /* Include both edges of the explicit integer-bit range.
             * MPFR's wider exponents let us inspect a trapped result. */
            a.se=next_value()%32767;
            b.se=next_value()%32767;
            if (i%7==0) a.se=i&1 ? 0 : 32766;
            if (i%11==0) b.se=i&2 ? 0 : 32766;
        }
        if (i%3==0) { a.sig &= ~2047ULL; b.sig &= ~2047ULL; }
        if (i%4==0) { b.se=a.se; b.sig=a.sig ^ (i%8 ? 1 : 0); }
        if (i%5==0) { a.se=16383; b.se=16383-i%128; }
        if (i&1) a.se|=32768;
        if (i&2) b.se|=32768;

        for (unsigned k=0; k<sizeof(ops)/sizeof(*ops); ++k)
        for (unsigned prec=0; prec<3; ++prec)
        for (unsigned mode=0; mode<4; ++mode) {
            unsigned op=ops[k], bits=widths[prec];
            Real src=b, lhs=a;
            bool sgl=op==0x24 || op==0x27;
            if (sgl) {
                lhs.sig &= UINT64_MAX<<40;
                src.sig &= UINT64_MAX<<40;
                bits=24;
            }
            set_real(x,lhs);
            if (op==4) src.se &= 32767;
            set_real(y,src);
            if (!op || op==1 || op==3) bits=64;
            mpfr_set_prec(z,bits);
            mpfr_rnd_t rnd=modes[mode];
            int inex=reference(op,z,x,y,rnd);
            struct m060_result_fp r=m060_calculate(op,(prec<<6)|(mode<<4),a,op==4 ? src : b);
            int sign=mpfr_signbit(z) ? 32768 : 0;
            int exp=mpfr_zero_p(z) ? -16383 : mpfr_get_exp(z)-1;
            int max=sgl || bits==64 ? 16383 : bits==53 ? 1023 : 127;
            int min=max==16383 ? -16383 : 1-max;
            /* Tininess is detected before rounding. */
            bool up=sign ? inex<0 : inex>0;
            bool tiny=exp<min || (exp==min && up && mpfr_cmp_si_2exp(z,sign ? -1 : 1,min)==0);
            unsigned trap=mpfr_zero_p(z) ? 0 : exp>max ? 53 : tiny ? 51 : 0;
            if (!mpfr_zero_p(z)) mpfr_mul_2si(z,z,63-exp,MPFR_RNDN);
            mpfr_abs(z,z,MPFR_RNDN);
            uint64_t sig=mpfr_get_uj(z,MPFR_RNDN);
            if (r.vector!=trap || r.value.sig!=sig || r.value.se!=(sign|((exp+16383)&32767)) ||
                !!(r.flags & X_INEX)!=!!inex) {
                fprintf(stderr,"trial=%u op=%x precision=%d mode=%d got %x:%016llx %x v%u expected %x:%016llx inexact=%d v%u\n",
                    i,op,bits,mode,r.value.se,(unsigned long long)r.value.sig,r.flags,r.vector,
                    sign|((exp+16383)&32767),(unsigned long long)sig,inex,trap);
                return 1;
            }
            if (trap) {
                /* Enabling INEX together with the range exception must
                 * preserve its priority and full-width handler operand. */
                struct m060_result_fp enabled=m060_calculate(op,0xff00|(prec<<6)|(mode<<4),
                                                             a,op==4 ? src : b);
                assert(enabled.vector==trap && enabled.flags==r.flags);
                assert(enabled.operand.sig==r.operand.sig && enabled.operand.se==r.operand.se);
                range++;
                mpfr_set_prec(z,64);
                reference(op,z,x,y,rnd);
                int full=mpfr_get_exp(z)-1;
                mpfr_mul_2si(z,z,63-full,MPFR_RNDN);
                mpfr_abs(z,z,MPFR_RNDN);
                assert(r.operand.sig==mpfr_get_uj(z,MPFR_RNDN));
                assert(r.operand.se==(sign|((full+16383+(trap==51 ? 0x6000 : -0x6000))&32767)));
            }
            unsigned expected=(inex ? X_INEX|8 : 0) |
                (trap==53 ? X_OVFL|64|8 : trap==51 ? X_UNFL|(inex ? 32 : 0) : 0);
            assert((r.flags & 0xffff)==expected);
            if (prec && k<sizeof(narrow)/sizeof(*narrow)) {
                /* Plain FMOVE bypasses FPCR precision, so recompute
                 * the reference at the explicit target width below. */
                unsigned opcode=narrow[k] | (prec==2 ? 4 : 0);
                for(unsigned ctl=0;ctl<3;ctl++) {
                    unsigned control=(ctl<<6)|(mode<<4)|X_INEX;
                    struct m060_result_fp exp_result=m060_calculate(opcode,control,a,op==4 ? src : b);
                    if (op) {
                        assert(exp_result.value.se==r.value.se && exp_result.value.sig==r.value.sig);
                        assert(exp_result.flags==r.flags && exp_result.vector==(trap ? trap : inex ? 49 : 0));
                    } else {
                        mpfr_set_prec(z,widths[prec]);
                        int lost=mpfr_set(z,y,rnd);
                        int power=mpfr_get_exp(z)-1;
                        mpfr_mul_2si(z,z,63-power,MPFR_RNDN);
                        mpfr_abs(z,z,MPFR_RNDN);
                        assert(exp_result.value.sig==mpfr_get_uj(z,MPFR_RNDN));
                        assert(exp_result.value.se==(sign|((power+16383)&32767)));
                        assert(!!(exp_result.flags & X_INEX)==!!lost);
                    }
                    ++overrides;
                }
            }
            ++total;
        }
    }
    printf("MPFR %u enabled range exception operands passed\n",range);
    printf("Explicit single/double: %u FPCR override checks passed\n",overrides);
    unsigned conversions=0;
    mpfr_set_prec(z,64);
    for (unsigned bits=8;bits<=32;bits*=2) {
        int64_t limit=INT64_C(1)<<(bits-1);
        for (int boundary=-1;boundary<=1;boundary++)
        for (int offset=-32;offset<=32;offset++)
        for (unsigned mode=0;mode<4;mode++) {
            int64_t n=boundary*limit*8+offset;
            mpfr_set_sj_2exp(x,n,-3,MPFR_RNDN);
            int inex=mpfr_rint(z,x,modes[mode]);
            int64_t v=mpfr_get_sj(z,MPFR_RNDN);
            unsigned status=inex ? X_INEX : 0;
            if (v>=limit || v< -limit) {
                v=v<0 ? -limit : limit-1;
                status=X_OPERR;
            }
            uint64_t mag=n<0 ? -n : n;
            unsigned shift=mag ? __builtin_clzll(mag) : 0;
            Real input={mag<<shift,mag ? (16383+60-shift)|(n<0 ? 32768 : 0) : 0};
            struct m060_result_fp r=m060_integer(input,bits,mode<<4);
            assert(r.value.sig==((uint64_t)v&(2*limit-1)) && (r.flags&0xff00)==status);
            ++conversions;
        }
    }
    printf("MPFR %u integer conversion boundaries passed\n",conversions);
    mpfr_clears(x,y,z,(mpfr_ptr)0);
    printf("MPFR %s: %u arithmetic and rounding cases passed\n",mpfr_get_version(),total);
}
