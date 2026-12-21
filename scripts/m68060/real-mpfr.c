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

int main(void)
{
    unsigned ops[] = {0x22,0x28,0x23,0x20,4,0,0x18,0x1a,1,3};
    mpfr_rnd_t modes[] = {MPFR_RNDN,MPFR_RNDZ,MPFR_RNDD,MPFR_RNDU};
    unsigned widths[]={64,24,53}, total=0;
    mpfr_t x,y,z;
    mpfr_inits2(64,x,y,z,(mpfr_ptr)0);
    for (unsigned i=0; i<8192; ++i) {
        uint64_t j=UINT64_C(1)<<63;
        Real a={next_value()|j, next_value()%800+15983};
        Real b={next_value()|j, next_value()%800+15983};
        /* Include large exponent gaps. Keep products and quotients
         * within extended range so MPFR can check the unwrapped value. */
        if (i>=4096) {
            a.se=8383+next_value()%16000;
            b.se=8383+next_value()%16000;
        }
        if (i%3==0) { a.sig &= ~2047ULL; b.sig &= ~2047ULL; }
        if (i%4==0) { b.se=a.se; b.sig=a.sig ^ (i%8 ? 1 : 0); }
        if (i%5==0) { a.se=16383; b.se=16383-i%128; }
        if (i&1) a.se|=32768;
        if (i&2) b.se|=32768;
        set_real(x,a);
        for (unsigned k=0; k<sizeof(ops)/sizeof(*ops); ++k)
        for (unsigned prec=0; prec<3; ++prec)
        for (unsigned mode=0; mode<4; ++mode) {
            unsigned op=ops[k], bits=widths[prec];
            Real src=b;
            if (op==4) src.se &= 32767;
            set_real(y,src);
            if (!op || op==1 || op==3) bits=64;
            mpfr_set_prec(z,bits);
            mpfr_rnd_t rnd=modes[mode];
            int inex;
            switch (op) {
                case 0x22: inex=mpfr_add(z,x,y,rnd); break;
                case 0x28: inex=mpfr_sub(z,x,y,rnd); break;
                case 0x23: inex=mpfr_mul(z,x,y,rnd); break;
                case 0x20: inex=mpfr_div(z,x,y,rnd); break;
                case 4: inex=mpfr_sqrt(z,y,rnd); break;
                case 1: case 3: inex=mpfr_rint(z,y,op==3 ? MPFR_RNDZ : rnd); break;
                case 0x18: inex=mpfr_abs(z,y,rnd); break;
                case 0x1a: inex=mpfr_neg(z,y,rnd); break;
                default: inex=mpfr_set(z,y,rnd); break;
            }
            struct m060_result_fp r=m060_calculate(op,(prec<<6)|(mode<<4),a,src);
            int sign=mpfr_signbit(z) ? 32768 : 0;
            int exp=mpfr_zero_p(z) ? -16383 : mpfr_get_exp(z)-1;
            unsigned trap=0;
            if (bits==24 && !mpfr_zero_p(z)) trap=exp>127 ? 53 : exp< -126 ? 51 : 0;
            if (bits==53 && !mpfr_zero_p(z)) trap=exp>1023 ? 53 : exp< -1022 ? 51 : 0;
            if (!mpfr_zero_p(z)) mpfr_mul_2si(z,z,63-exp,MPFR_RNDN);
            mpfr_abs(z,z,MPFR_RNDN);
            uint64_t sig=mpfr_get_uj(z,MPFR_RNDN);
            if (r.vector!=trap || r.value.sig!=sig || r.value.se!=(sign|(exp+16383)) ||
                !!(r.flags & X_INEX)!=!!inex) {
                fprintf(stderr,"trial=%u op=%x precision=%d mode=%d got %x:%016llx %x v%u expected %x:%016llx inexact=%d v%u\n",
                    i,op,bits,mode,r.value.se,(unsigned long long)r.value.sig,r.flags,r.vector,
                    sign|(exp+16383),(unsigned long long)sig,inex,trap);
                return 1;
            }
            ++total;
        }
    }
    mpfr_clears(x,y,z,(mpfr_ptr)0);
    printf("MPFR %s: %u arithmetic and rounding cases passed\n",mpfr_get_version(),total);
}
