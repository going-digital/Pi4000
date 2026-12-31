/* SPDX-License-Identifier: MPL-2.0 */
static void hybrid_register_tests(void)
{
    extern block hmove,habs,hneg,htst,hmul,hdiv,hint,htrunc;
    block *fn[]={hmove,habs,hneg,htst,hmul,hdiv,hint,htrunc};
    unsigned ops[]={0,0x18,0x1a,0x3a,0x27,0x24,1,3};
    uint64_t seed=0x158;
    for (unsigned k=0;k<8;k++) {
        unsigned hits=0;
        for (unsigned i=0;i<8192;i++) {
            strict_reset();
            cpu.FPActive=(i%31)!=0;
            cpu.FPValid=i%19==0 ? 2 : i%17==0 ? 1 : 128;
            union { uint64_t u; double d; } a,b;
            seed=seed*6364136223846793005ULL+1;
            a.u=(seed&0x800fffffffffffffULL)|((uint64_t)(963+i%121)<<52);
            seed=seed*6364136223846793005ULL+1;
            b.u=(seed&0x800fffffffffffffULL)|((uint64_t)(963+(i/7)%121)<<52);
            if (i%11==0) a.u&=1ULL<<63;
            if (i%13==0) b.u&=1ULL<<63;
            if (i%37==0) b.d=0x1p200;
            if (i%41==0) b.d=0x1p-1074;
            if (i%47==0) b.u=0x7ff0000000000001ULL;
            if (i%53==0) a.d=__builtin_inf();
            unsigned control=i%2 ? 0 : ((i>>1)&15)<<4 | ((i>>5)&255)<<8;
            struct result r={.start_pc=0x4000,.fp0=a.d,.fp1=b.d,
                             .fpsr=0x0fabffa0,.fpcr=control,.sr=0x15};
            unsigned valid=cpu.FPValid;
            execute(&cpu,fn[k],&r);
            assert(r.sr==0x15 && r.fpcr==control && !__builtin_memcmp(&r.fp1,&b.d,8));
            if (cpu.DispatchRequest) {
                assert(r.pc==0x4000 && r.fpsr==0x0fabffa0 && r.fpiar==0);
                assert(!__builtin_memcmp(&r.fp0,&a.d,8) && cpu.FPValid==valid);
                continue;
            }
            assert(cpu.FPActive && !(valid&2));
            assert(!(k==4 || k==5) || !(valid&1));
            struct m060_result_fp ref=m060_calculate(ops[k],control,
                                          m060_unpack(a.u,64),m060_unpack(b.u,64));
            uint64_t expected=k==3 ? a.u : m060_pack(ref.value,64);
            assert(!ref.vector && r.pc==0x4004 && r.fpiar==0x4000);
            assert(r.fpsr==(0xab00a0|ref.flags) && !__builtin_memcmp(&expected,&r.fp0,8));
            assert(cpu.FPValid==(k==3 ? valid : valid&~1u));
            hits++;
        }
        assert(hits>1500);
        printf("Hybrid FP op %02x: %u direct, %u restart checks\n",ops[k],hits,8192-hits);
    }
    /* FMOVE FP1,FP0 followed by FADD/FSUB FP2,FP0. A failed guard
     * must preserve the move and restart at the arithmetic instruction. */
    extern block move_add,move_sub;
    extern block move_square,move_product,move_reverse,move_chain;
    extern block eager_move_add,eager_move_sub,eager_move_square,eager_move_product,
                 eager_move_reverse,eager_move_chain;
    block *fast[]={move_add,move_sub,move_square,move_product,move_reverse,move_chain};
    block *eager[]={eager_move_add,eager_move_sub,eager_move_square,eager_move_product,
                    eager_move_reverse,eager_move_chain};
    const double values[]={0.,-0.,1.,-1.,0x1.000002p0,-0x1.000002p0,0x1p-60,0x1p60,
                           0x1p-61,0x1p61,0x1p-1074,__builtin_inf(),__builtin_nan("")};
    unsigned restarts=0;
    for (unsigned i=0;i<12288;i++) {
        unsigned k=i%6;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPValid=i%7==0 ? 1u<<((i/7)%4) : 0;
        struct result a={.start_pc=0x4000,.fp0=17,.fp1=values[i/6%13],
                         .fp2_7={values[i/78%13]},.fpsr=0x0fabffa0,.fpiar=0x5678,
                         .fpcr=((i/1014)%4)*16 | ((i/13&1) ? X_INEX : 0),.sr=0x271f};
        struct result b=a;
        struct M68KState before=cpu;
        execute(&cpu,fast[k],&a);
        unsigned request=cpu.DispatchRequest, valid=cpu.FPValid;
        cpu=before;
        execute(&cpu,eager[k],&b);
        assert(cpu.DispatchRequest==request && cpu.FPValid==valid);
        assert(a.pc==b.pc && a.fpiar==b.fpiar && a.fpsr==b.fpsr);
        assert(a.sr==b.sr && a.fpcr==b.fpcr);
        assert(!__builtin_memcmp(&a.fp0,&b.fp0,16));
        assert(!__builtin_memcmp(a.fp2_7,b.fp2_7,sizeof a.fp2_7));
        if (request && a.pc!=0x4000) ++restarts;
    }
    assert(restarts);
    printf("Hybrid move flags: 12288 comparisons, %u later restarts matched\n",restarts);
    /* Without PC coalescing the move's PC update must still execute. */
    extern block explicit_move_square;
    strict_reset();
    cpu.FPActive=1;
    struct result explicit_pc={.start_pc=0x4000,.fp1=-2};
    execute(&cpu,explicit_move_square,&explicit_pc);
    assert(!cpu.DispatchRequest && explicit_pc.pc==0x4008 &&
           explicit_pc.fpiar==0x4004 && explicit_pc.fp0==4);
    unsigned zeros=0;
    for (unsigned i=0;i<48;i++) {
        strict_reset();
        cpu.FPActive=1;
        unsigned op=i&1 ? 0x28 : 0x22;
        double a=i&2 ? -0.0 : 0.0, b=i&4 ? -0.0 : 0.0;
        if (i>=32) {
            a=i&2 ? -1 : 1;
            b=op==0x28 ? a : -a;
        }
        unsigned control=(i>>3&3)<<4;
        struct result z={.start_pc=0x4000,.fp0=42,.fp1=a,.fp2_7={b},
                         .fpcr=control,.fpsr=0x0fabffa0};
        execute(&cpu,i&1 ? move_sub : move_add,&z);
        uint64_t ua,ub;
        __builtin_memcpy(&ua,&a,8);
        __builtin_memcpy(&ub,&b,8);
        struct m060_result_fp ref=m060_calculate(control ? 0 : op,control,
            m060_unpack(ua,64),m060_unpack(control ? ua : ub,64));
        uint64_t bits=m060_pack(ref.value,64);
        assert(!__builtin_memcmp(&bits,&z.fp0,8) && z.fpsr==(0xab00a0|ref.flags));
        assert(!!cpu.DispatchRequest==!!control && z.fpcr==control);
        assert(z.pc==(control ? 0x4004 : 0x4008) && z.fpiar==z.pc-4);
        if (!control) zeros++;
    }
    printf("Hybrid signed zeros: %u direct, %u precise restarts\n",zeros,48-zeros);
    /* The first MOVE replaces an extended shadow. An enabled INEX2
     * on the following square must restart at that square, leaving the
     * MOVE visible and every later destination untouched. */
    extern block squares;
    strict_reset();
    cpu.FPActive=1;
    put_real(1,16383,UINT64_C(0x8000000000000001));
    struct result r={.fp0=0x1.000002p0,.fp1=1,.fp2_7={3},.fpcr=X_INEX,
                     .start_pc=0x4000,.fpsr=0x01abfea0};
    execute(&cpu,squares,&r);
    assert(cpu.DispatchRequest && r.pc==0x4004 && r.fpiar==0x4000);
    assert(!cpu.FPValid && r.fp1==r.fp0 && r.fp2_7[0]==3 && r.fpsr==0xab00a0);
    cpu.DispatchRequest=0;
    cpu.PC=r.pc;
    cpu.FPCR=r.fpcr;
    cpu.FPSR=r.fpsr;
    cpu.FP[0].d=r.fp0;
    cpu.FP[1].d=r.fp1;
    fp_step(0xf200,0x00a7);
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4004 && (cpu.FPSR&X_INEX));
    assert((cpu.FPException[0]&65535)==0xe001);
    /* FSGLDIV by zero must leave both operands intact for vector 50. */
    strict_reset();
    cpu.FPActive=1;
    r=(struct result){.fp0=3,.fp1=0,.fpcr=X_DZ,.start_pc=0x4000};
    execute(&cpu,hdiv,&r);
    assert(cpu.DispatchRequest && r.pc==0x4000 && r.fp0==3 && !r.fpsr);
    cpu.DispatchRequest=0;
    cpu.FPCR=r.fpcr;
    cpu.FP[0].d=r.fp0;
    fp_step(0xf200,0x0424);
    assert(cpu.FPFrame==0xe000 && cpu.FPIAR==0x4000 && (cpu.FPSR&X_DZ));
    assert((cpu.FPException[0]&65535)==0xe002);
    for (unsigned i=0;i<65536;i++) {
        strict_reset();
        unsigned ea=16383+(i%101),eb=ea-(i%66);
        seed=seed*6364136223846793005ULL+1;
        uint64_t a=seed|(1ULL<<63);
        seed=seed*6364136223846793005ULL+1;
        uint64_t b=seed|(1ULL<<63);
        if (!(i%17)) {b=a;eb=ea;}
        if (!(i%23)) {a=UINT64_MAX;b=1ULL<<63;eb=ea-1;}
        put_real(0,ea|((i&1)<<15),a);
        put_real(1,eb|((i&2)<<14),b);
        uint16_t ext=i&4 ? 0x0422 : 0x0428;
        desc_write(0,cpu.PC,0xf2000000|ext);
        struct M68KState fast=cpu;
        assert(m060_fp_run(&fast,physical_ram+cpu.PC,4)==1);
        fp_step(0xf200,ext);
        assert(!__builtin_memcmp(&fast,&cpu,M060_ARCH_BYTES));
    }
    puts("Hybrid extended add/sub: 65536 results and flags matched");
}
