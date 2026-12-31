/* SPDX-License-Identifier: MPL-2.0
 * Mixed register traces representative of a quadratic escape test.
 * Replay the generated code until its first exit, then run the same
 * bounded fallback as the kernel. Excludes integer loop and display. */
#ifdef CM5_RELAXED_FP64
/* Evaluate each operation separately, including rounding between
 * operations. Outside the input guard the scalar strict path runs. */
static bool relaxed_reference(unsigned part)
{
    unsigned live=part ? 0x5f : 0x41;
    if (cpu.FPValid & (part ? 0x5f : 0xc7)) return false;
    for (unsigned i=0;i<8;i++) if (live&(1u<<i)) {
        uint64_t u=cpu.FP[i].u64;
        unsigned exp=(u>>52)&2047;
        if ((u<<1) && (exp<963 || exp>1083)) return false;
    }
    for (unsigned i=0;i<6+part;i++) {
        unsigned w=mixed_ops[part][i],d=(w>>7)&7;
        double x=cpu.FP[d].d,y=cpu.FP[(w>>10)&7].d;
        volatile double result;
        switch (w&127) {
        case 0: result=y; break;
        case 0x22: result=x+y; break;
        case 0x28: result=x-y; break;
        case 0x27: result=(float)(x*y); break;
        default: abort();
        }
        cpu.FP[d].d=result;
        cpu.FPSR=(cpu.FPSR&0x00ff00ff) | (cpu.FP[d].u64>>63 ? X_N : 0) |
                 (result==0 ? X_Z : 0);
        cpu.FPIAR=cpu.PC;
        cpu.PC+=4;
    }
    return true;
}
#endif

static void hybrid_profile(bool verify)
{
    extern block squares,update;
    unsigned exits[128]={0}, trips=0, translated=0, software=0;
    clock_t start=clock();
    for (unsigned sample=0;sample<1024;sample++) {
        strict_reset();
        cpu.FPActive=1;
        cpu.FPFrame=0x6000;
        cpu.FP[3].d=(float)((int)(sample%32)-22)/16.0f;
        cpu.FP[4].d=(float)((int)(sample/32)-16)/16.0f;
        for (unsigned iter=0;iter<48;iter++) {
            ++trips;
            for (unsigned part=0;part<2;part++) {
                unsigned n=6+part;
                struct M68KState saved;
                if (verify) saved=cpu;
                struct result r={.start_pc=0x4000,.fpsr=cpu.FPSR};
                __builtin_memcpy(&r.fp0,cpu.FP,16);
                __builtin_memcpy(r.fp2_7,cpu.FP+2,48);
                cpu.DispatchRequest=0;
                execute(&cpu,part ? update : squares,&r);
                __builtin_memcpy(cpu.FP,&r.fp0,16);
                __builtin_memcpy(cpu.FP+2,r.fp2_7,48);
                cpu.FPSR=r.fpsr;
                if (verify) cpu.FPIAR=r.fpiar;
                cpu.PC=r.pc;
                unsigned at=(r.pc-0x4000)/4;
                assert(at<=n && !!cpu.DispatchRequest==(at<n));
                translated+=at;
                if (at<n) {
                    exits[mixed_ops[part][at]&127]++;
                    uint8_t code[28];
                    for(unsigned j=at;j<n;j++) {
                        code[j*4]=0xf2; code[j*4+1]=0;
                        code[j*4+2]=mixed_ops[part][j]>>8;
                        code[j*4+3]=mixed_ops[part][j];
                    }
                    unsigned count=m060_fp_run(&cpu,code+4*at,4*(n-at));
                    assert(count==n-at);
                    software+=count;
                }
                if (verify) {
                    struct M68KState mixed=cpu;
                    cpu=saved;
                    cpu.PC=0x4000;
#ifdef CM5_RELAXED_FP64
                    if (!relaxed_reference(part))
#endif
                        for(unsigned j=0;j<n;j++) fp_step(0xf200,mixed_ops[part][j]);
                    assert(cpu.PC==mixed.PC && cpu.FPSR==mixed.FPSR &&
                           cpu.FPIAR==mixed.FPIAR && cpu.FPValid==mixed.FPValid);
                    for (unsigned j=0;j<8;j++) {
                        assert(cpu.FP[j].u64==mixed.FP[j].u64);
                        if (cpu.FPValid&(1u<<j))
                            assert(cpu.FPSig[j]==mixed.FPSig[j] && cpu.FPExp[j]==mixed.FPExp[j]);
                    }
                    cpu=mixed;
                }
                if (!part && cpu.FP[7].d>4) goto escaped;
            }
        }
escaped: ;
    }
    if (verify) {
#ifdef CM5_RELAXED_FP64
        printf("Hybrid mixed: %u operations matched FP64 reference\n",translated+software);
#else
        printf("Hybrid mixed: %u operations matched single stepping\n",translated+software);
#endif
        return;
    }
    printf("Hybrid mixed: %u iterations, %u translated, %u software, exits MOVE=%u SGLMUL=%u ADD=%u SUB=%u, %.1f ns/iteration (Mac harness)\n",
           trips,translated,software,exits[0],exits[39],exits[34],exits[40],
           1e9*(clock()-start)/CLOCKS_PER_SEC/trips);
}

/* Force precision exits in the middle of a trace. A guard failure
 * must leave exactly the state of the unfused translation. */
static void expression_guards(void)
{
    extern block squares,update,unfused_squares,unfused_update;
    unsigned restarts=0;
    for (unsigned i=0;i<8192;i++) {
        unsigned part=i&1;
        strict_reset();
        cpu.FPActive=1;
        struct result a={.start_pc=0x4000,.fpiar=0x456,.fpsr=0x0fabff00,
            .sr=0x271f,.fp0=0x1.000002p0,.fp1=1,.fp2_7={0.25,1,1,1,0x1.000002p0,0}};
        switch ((i>>1)%8) {
        case 0: a.fpcr=X_INEX; break;
        case 1: a.fpcr=16*(1+(i/16)%15); break;
        case 2: cpu.FPActive=0; break;
        case 3: cpu.FPValid=1u<<((i/16)%3); break;
        case 4: a.fp0=0x1p61; break;
        case 5: a.fp0=0x1p-61; break;
        case 6: a.fp0=__builtin_inf(); break;
        case 7: a.fp0=0x1p-1074; break;
        }
        a.fp2_7[4]=(i&16 ? -1 : 1)*(1.0+(i>>5)*0x1p-23);
        struct result b=a;
        struct M68KState before=cpu;
        execute(&cpu,part ? update : squares,&a);
        unsigned request=cpu.DispatchRequest, valid=cpu.FPValid;
        cpu=before;
        execute(&cpu,part ? unfused_update : unfused_squares,&b);
        assert(request==cpu.DispatchRequest && valid==cpu.FPValid);
        assert(a.sr==b.sr && a.pc==b.pc && a.fpcr==b.fpcr);
        assert(a.fpsr==b.fpsr && a.fpiar==b.fpiar);
        assert(!__builtin_memcmp(&a.fp0,&b.fp0,16));
        assert(!__builtin_memcmp(a.fp2_7,b.fp2_7,sizeof a.fp2_7));
        if (request && a.pc>0x4000) ++restarts;
    }
    assert(restarts);
    printf("Mixed expression guards: 8192 matched, %u later restarts\n",restarts);
    /* A tiny addend must fail the TwoSum check, while the preceding
     * square and register moves stay observable on strict replay. */
    strict_reset();
    cpu.FPActive=1;
    struct result r={.start_pc=0x4000,.fp0=1,.fp2_7={0,0,0,0,0x1p-40,0}};
    execute(&cpu,squares,&r);
#ifdef CM5_RELAXED_FP64
    assert(!cpu.DispatchRequest && r.pc==0x4018 && r.fp2_7[5]==1);
    /* The relaxed path uses binary64 operands but must round the
     * product before the following addition doubles it. */
    strict_reset();
    cpu.FPActive=1;
    r=(struct result){.start_pc=0x4000,.fp0=0x1.000003p0,.fp2_7={0,0,0,0,0x1.000003p0,0}};
    execute(&cpu,update,&r);
    assert(!cpu.DispatchRequest && r.pc==0x401c);
    assert(r.fp2_7[4]==2.0*(float)(0x1.000003p0*0x1.000003p0));
#else
    assert(cpu.DispatchRequest && r.pc==0x4014 && r.fpiar==0x4010);
    assert(r.fp1==1 && r.fp2_7[0]==0x1p-80 && r.fp2_7[5]==1);
#endif
}

/* Exercise complete traces and precise prefixes with larger exponent
 * differences than the fixed replay and with negative or zero inputs. */
static void expression_samples(void)
{
    extern block squares,update;
    uint64_t seed=0x68060170;
    unsigned completed=0;
    for (unsigned i=0;i<8192;i++) {
        unsigned part=i&1;
        strict_reset();
        cpu.FPActive=1;
        cpu.FPFrame=0x6000;
        cpu.FPSR=0x0fabff00|(i&0xf0);
        for (unsigned j=0;j<8;j++) {
            seed=seed*6364136223846793005ULL+1;
            unsigned exp=963+(seed>>32)%121;
            cpu.FP[j].u64=(seed&0x800fffffffffffffULL)|((uint64_t)exp<<52);
            if ((seed>>40)%13==0) cpu.FP[j].u64&=1ULL<<63;
        }
        struct result r={.start_pc=cpu.PC,.fpsr=cpu.FPSR};
        __builtin_memcpy(&r.fp0,cpu.FP,16);
        __builtin_memcpy(r.fp2_7,cpu.FP+2,48);
        execute(&cpu,part ? update : squares,&r);
        unsigned n=(r.pc-0x4000)/4;
        assert(n<=6+part && !!cpu.DispatchRequest==(n<6+part));
        if (!cpu.DispatchRequest) completed++;
        cpu.DispatchRequest=0;
#ifdef CM5_RELAXED_FP64
        assert(n==6+part && relaxed_reference(part));
#else
        for (unsigned j=0;j<n;j++) fp_step(0xf200,mixed_ops[part][j]);
#endif
        assert(cpu.PC==r.pc && cpu.FPIAR==r.fpiar && cpu.FPSR==r.fpsr);
        assert(!__builtin_memcmp(&r.fp0,cpu.FP,16));
        assert(!__builtin_memcmp(r.fp2_7,cpu.FP+2,48));
    }
    printf("Mixed exponent sweep: %u completed, %u precise prefixes matched\n",
           completed,8192-completed);
}
