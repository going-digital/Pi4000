/* SPDX-License-Identifier: MPL-2.0 */
static void fp_matrix(void)
{
    typedef struct m060_real Real;
    typedef struct m060_result_fp Result;
    const uint64_t j=UINT64_C(1)<<63, q=j>>1;
    Real one={j,0x3fff}, zero={0}, inf={0,0x7fff};
    Real quiet={j|q|37,0x7fff}, signal={j|7,0xffff};
    /* MC68060UM table 6-6: infinity ignores the explicit integer bit.
     * Exercise both operand orders and both signs, including the low
     * payload bit that distinguishes infinity from a signalling NaN. */
    for (unsigned sign=0;sign<2;sign++) {
        unsigned se=0x7fff|(sign<<15);
        for (unsigned k=0;k<4;k++) {
            Real a={k&1 ? j : 0,se}, b={k&2 ? j : 0,se};
            Result cmp=m060_calculate(0x38,0xffff,a,b);
            assert(!cmp.vector && (cmp.flags&X_Z));
            b.sig|=1;
            assert(m060_calculate(0x38,X_SNAN,a,b).vector==54);
        }
        for (unsigned bit=0;bit<62;bit++) {
            uint64_t payload=UINT64_C(1)<<bit;
            for (unsigned integer=0;integer<2;integer++) {
                Real x={payload|(integer ? j : 0),se};
                strict_reset();
                cpu.FPCR=X_SNAN|X_OPERR|X_INEX;
                put_real(0,0x3fff,j);
                put_real(1,x.se,x.sig);
                fp_step(0xf200,0x0422);
                assert(cpu.FPSig[0]==j && cpu.FPException[0]==((se<<16)|0xe006));
                mapped_run(mmu_save);
                assert(peek32(0x8000)==((se<<16)|0xe006));
                assert(peek32(0x8004)==x.sig>>32 && peek32(0x8008)==(uint32_t)x.sig);
                mapped_run(mmu_restore);
                assert(cpu.FPFrame==0xe000 && cpu.FPException[1]==x.sig>>32 &&
                       cpu.FPException[2]==(uint32_t)x.sig);
                for (unsigned mode=0;mode<4;mode++) {
                    Result r=m060_calculate(0x22,mode<<4,one,x);
                    assert(!r.vector && r.value.sig==(x.sig|q) && r.value.se==se);
                    Real u={payload,sign ? 0x8001 : 1};
                    assert(m060_calculate(0x22,mode<<4,one,u).vector==55);
                }
            }
        }
    }
    for (unsigned mask=0;mask<256;mask++) {
        unsigned control=mask<<8;
        for (unsigned k=0;k<4;k++) {
            Real a=k&1 ? signal : quiet, b=k&2 ? signal : quiet;
            Result r=m060_calculate(0x22,control,a,b);
            assert(r.vector==(k && (control&X_SNAN) ? 54 : 0));
            assert(r.value.sig==(a.sig|q) && r.value.se==a.se);
            assert((r.flags&0xffff)==(k ? X_SNAN|128 : 0));
            assert(r.operand.sig==b.sig && r.operand.se==b.se);
        }
        for (unsigned bits=8;bits<=32;bits*=2) {
            Result r=m060_integer(signal,bits,control);
            assert(r.vector==(control&X_SNAN ? 54 : control&X_OPERR ? 52 : 0));
            assert(r.value.sig==((signal.sig|q)>>(64-bits)));
        }
        for (unsigned signs=0;signs<4;signs++) {
            Real z={0,signs&1 ? 0x8000 : 0}, b={0,signs&2 ? 0x8000 : 0};
            Real f={j,0x3fff|z.se}, huge={0,0x7fff|b.se};
            Result r=m060_calculate(0x20,control,f,b);
            assert(r.vector==(control&X_DZ ? 50 : 0));
            assert(r.value.se==(0x7fff|(z.se^b.se)) && !r.value.sig);
            r=m060_calculate(0x23,control,z,huge);
            assert(r.vector==(control&X_OPERR ? 52 : 0) && (r.flags&X_NAN));
            r=m060_calculate(0x20,control,f,huge);
            assert(!r.vector && !r.value.sig && r.value.se==(z.se^b.se));
            for (unsigned mode=0;mode<4;mode++) {
                unsigned fpcr=control|(mode<<4);
                r=m060_calculate(0x28,fpcr,z,b);
                assert(!r.vector && !r.value.sig &&
                       r.value.se==(z.se!=b.se ? z.se : mode==2 ? 0x8000 : 0));
                r=m060_calculate(0x23,fpcr,z,b);
                assert(!r.vector && !r.value.sig && r.value.se==(z.se^b.se));
                r=m060_calculate(0x20,fpcr,b,f);
                assert(!r.vector && !r.value.sig && r.value.se==(z.se^b.se));
                r=m060_calculate(0x22,fpcr,z,b);
                assert(!r.vector && !r.value.sig);
                assert(r.value.se==(z.se==b.se ? z.se : mode==2 ? 0x8000 : 0));
            }
        }
        assert(m060_calculate(0x20,control,inf,inf).vector==(control&X_OPERR ? 52 : 0));
        assert(m060_calculate(0x20,control,zero,zero).vector==(control&X_OPERR ? 52 : 0));
        assert(m060_calculate(0x22,control,one,(Real){1,0}).vector==55);
        assert(m060_calculate(0x22,control,one,(Real){j,0x3fbe}).vector==(control&X_INEX ? 49 : 0));
        assert(m060_calculate(0x23,control,(Real){j,0},(Real){j,0x3ffe}).vector==51);
        Result r=m060_calculate(0x23,control,(Real){j+1,0x7ffe},(Real){j+1,0x4000});
        assert(r.vector==53 && (r.flags&X_INEX));
        /* Both operands fit single precision. The product and quotient
         * exceed its range and still have exact extended exponents. */
        Real big={j,0x3fff+100}, small={j,0x3fff-100};
        for (unsigned prec=0;prec<3;prec++) {
            r=m060_calculate(0x27,control|(prec<<6),big,big);
            assert(!r.vector && r.value.se==0x3fff+200 && r.value.sig==j);
            r=m060_calculate(0x24,control|(prec<<6),small,big);
            assert(!r.vector && r.value.se==0x3fff-200 && r.value.sig==j);
        }
    }
    puts("Strict 060 all 256 FPCR masks, NaN priority, signed zero, infinity and FSGL passed");
}

#define CHAIN(name,...) extern block name;
#include "fp-chains.inc"
#undef CHAIN
static void injected_chains(void)
{
    static const struct { block *fn; uint16_t ops[16]; } cases[]={
#define CHAIN(name,...) {name,{__VA_ARGS__}},
#include "fp-chains.inc"
#undef CHAIN
    };
    for (unsigned i=0;i<sizeof(cases)/sizeof(*cases);i++)
    for (unsigned mode=0;mode<4;mode++)
    for (unsigned fault=0;fault<2;fault++)
    for (unsigned mask=0;mask<256;mask++) {
        strict_reset();
        cpu.FPActive=1;
        struct result r={.start_pc=cpu.PC,.fp0=1,.fp1=2,
            .fp2_7={3,4,5,0.25,fault ? 0 : 2,4},.fpcr=(mask<<8)|(mode<<4),.fpsr=0x00050008};
        cpu.FPCR=r.fpcr;
        cpu.FPSR=r.fpsr;
        cpu.FP[0].d=r.fp0;
        cpu.FP[1].d=r.fp1;
        for (unsigned j=2;j<8;j++) cpu.FP[j].d=r.fp2_7[j-2];
        execute(&cpu,cases[i].fn,&r);
        unsigned done=fault ? i%16 : 16;
        assert(cpu.DispatchRequest==fault && r.pc==cpu.PC+done*4);
        cpu.DispatchRequest=0;
        for (unsigned j=0;j<done;j++) fp_step(0xf200,cases[i].ops[j]);
        assert(cpu.PC==r.pc && cpu.FPIAR==r.fpiar && cpu.FPSR==r.fpsr);
        assert(cpu.FP[0].d==r.fp0 && cpu.FP[1].d==r.fp1);
        for (unsigned j=2;j<8;j++) assert(cpu.FP[j].d==r.fp2_7[j-2]);
        if (fault) {
            fp_step(0xf200,cases[i].ops[done]);
            assert(cpu.FPIAR==r.pc && (cpu.FPSR&X_DZ));
            if (r.fpcr&X_DZ)
                assert(cpu.FPFrame==0xe000 && (cpu.FPException[0]&65535)==0xe002);
            else assert(cpu.FPFrame==0x6000 && (cpu.FPSR&X_I));
        }
    }
    puts("131072 seeded strict FP traces with all rounding modes, enable masks and injected division passed");
}
