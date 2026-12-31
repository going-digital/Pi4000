/* SPDX-License-Identifier: MPL-2.0
 * Deterministic complement to the random MPFR trials. MPFR has no
 * Motorola NaN payloads or unnormal encodings, so check those separately. */
static void edges(mpfr_t x,mpfr_t y,mpfr_t z,const mpfr_rnd_t *modes)
{
    const uint64_t j=UINT64_C(1)<<63;
    const unsigned ops[]={0x22,0x28,0x23,0x20,4};
    const unsigned widths[]={64,24,53};
    unsigned total=0, raw=0, hazards=0;
    /* Inputs on either side of exact half-ULP ties. An intermediate
     * rounding to 64 bits can turn a strict inequality into a tie. */
    for(unsigned p=0;p<3;p++)
    for(unsigned m=0;m<4;m++)
    for(unsigned sign=0;sign<=0x8000;sign+=0x8000)
    for(unsigned odd=0;odd<2;odd++)
    for(int delta=-3;delta<=3;delta++) {
        unsigned bits=widths[p], ctl=(p<<6)|(m<<4)|X_INEX;
        Real a={j+((uint64_t)odd<<(64-bits)),sign|16383};
        Real b={j+delta,sign|(16383-bits)};
        if(delta<0) { b.sig<<=1; --b.se; }
        set_real(x,a);
        set_real(y,b);
        mpfr_set_prec(z,64);
        mpfr_add(z,x,y,modes[m]);
        mpfr_prec_round(z,bits,modes[m]);
        mpfr_abs(z,z,MPFR_RNDN);
        mpfr_mul_2ui(z,z,63,MPFR_RNDN);
        uint64_t twice=mpfr_get_uj(z,MPFR_RNDN);
        int lost=mpfr_add(z,x,y,modes[m]);
        mpfr_abs(z,z,MPFR_RNDN);
        mpfr_mul_2ui(z,z,63,MPFR_RNDN);
        uint64_t sig=mpfr_get_uj(z,MPFR_RNDN);
        hazards+=sig!=twice;
        struct m060_result_fp r=m060_calculate(0x22,ctl,a,b);
        assert(r.value.se==a.se && r.value.sig==sig && r.vector==(lost ? 49u : 0u));
        assert(r.flags==((sign ? X_N : 0)|(lost ? X_INEX|8 : 0u)));
        total++;
    }
    assert(hazards);
    /* Cross signed zeros, infinities, exact and inexact finite inputs.
     * Exception enable changes delivery, never the mathematical oracle. */
    Real vals[]={{0,0},{0,0x8000},{0,0x7fff},{0,0xffff},{j,16383},{j,49151},
                 {j+1,16383},{UINT64_MAX,16382},{j+j/2,16384},{j,16383-100}};
    for(unsigned i=0;i<sizeof vals/sizeof *vals;i++)
    for(unsigned k=0;k<sizeof vals/sizeof *vals;k++)
    for(unsigned p=0;p<3;p++)
    for(unsigned m=0;m<4;m++)
    for(unsigned n=0;n<5;n++) {
        Real a=vals[i], b=vals[k];
        set_real(x,a);
        set_real(y,b);
        if((a.se&32767)==32767) mpfr_set_inf(x,a.se>>15 ? -1 : 1);
        if((b.se&32767)==32767) mpfr_set_inf(y,b.se>>15 ? -1 : 1);
        mpfr_set_prec(z,widths[p]);
        mpfr_clear_flags();
        int lost=reference(ops[n],z,x,y,modes[m]);
        bool invalid=mpfr_nan_p(z), div=mpfr_divby0_p();
        unsigned sign=!invalid && mpfr_signbit(z) ? 32768 : 0;
        unsigned flags=(sign ? X_N : 0) | (invalid ? X_NAN|X_OPERR|128 :
            mpfr_inf_p(z) ? X_I|(div ? X_DZ|16 : 0) :
            mpfr_zero_p(z) ? X_Z : lost ? X_INEX|8 : 0);
        unsigned vec=invalid ? 52 : div ? 50 : lost ? 49 : 0;
        Real expected={invalid ? UINT64_MAX : 0, sign};
        if(!mpfr_number_p(z)) expected.se|=32767;
        else if(!mpfr_zero_p(z)) {
            int e=mpfr_get_exp(z)-1;
            if(p==1 && e< -126) {
                flags|=X_UNFL|(lost ? 32 : 0);
                vec=51;
            }
            expected.se|=e+16383;
            mpfr_abs(z,z,MPFR_RNDN);
            mpfr_mul_2si(z,z,63-e,MPFR_RNDN);
            expected.sig=mpfr_get_uj(z,MPFR_RNDN);
        }
        for(unsigned enabled=0;enabled<2;enabled++) {
            unsigned ctl=(p<<6)|(m<<4)|(enabled ? 0xff00 : 0);
            struct m060_result_fp r=m060_calculate(ops[n],ctl,a,b);
            if(r.value.sig!=expected.sig || r.value.se!=expected.se ||
               r.flags!=flags || r.vector!=(enabled || vec==51 ? vec : 0)) {
                fprintf(stderr,"edge i=%u k=%u op=%x ctl=%x got %x:%016llx %x v%u expected %x:%016llx %x v%u\n",
                    i,k,ops[n],ctl,r.value.se,(unsigned long long)r.value.sig,r.flags,r.vector,
                    expected.se,(unsigned long long)expected.sig,flags,enabled || vec==51 ? vec : 0);
                abort();
            }
            total++;
        }
    }
    for(unsigned p=0;p<3;p++)
    for(unsigned m=0;m<4;m++)
    for(unsigned mask=0;mask<256;mask++)
    for(unsigned side=0;side<2;side++)
    for(unsigned kind=0;kind<4;kind++) {
        unsigned ctl=(mask<<8)|(p<<6)|(m<<4);
        Real one={j,16383}, special[]={{1,0},{j-1,16383},{j|1,0xffff},{(j>>1)|7,0x7fff}};
        Real v=special[kind], a=side ? one : v, b=side ? v : one;
        struct m060_result_fp r=m060_calculate(0x22,ctl,a,b);
        if(kind<2) {
            assert(r.vector==55 && r.operand.sig==b.sig && r.operand.se==b.se);
            assert(r.value.sig==a.sig && r.value.se==a.se);
        } else {
            assert(r.vector==(kind==2 && (ctl&X_SNAN) ? 54u : 0u));
            assert(r.value.sig==(v.sig|(j>>1)) && r.value.se==v.se);
            assert(r.flags==(X_NAN|(kind==2 ? X_N|X_SNAN|128 : 0)));
        }
        raw++;
    }
    printf("MPFR edges %u including %u double-rounding hazards, %u raw cases passed\n",total,hazards,raw);
}
