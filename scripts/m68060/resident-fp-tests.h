/* SPDX-License-Identifier: MPL-2.0 */
#ifdef HOST_FAST_FPU
/* Independent expected binary64 encodings, checked through both decoders. */
static unsigned fast_fp_tests(void)
{
    enum { pc=0x10000 };
    const uint64_t one=UINT64_C(0x3ff0000000000000),sign=UINT64_C(1)<<63;
    const uint64_t tiny=UINT64_C(1)<<52,half=one-tiny,ulp=one-53*tiny;
    const struct { unsigned op,control; uint64_t a,b,want; unsigned flags; } cases[]={
        {0x22,0,one,ulp,one,X_INEX|8},
        {0x22,0x30,one,ulp,one+1,X_INEX|8},
        {0x28,0,one,one,0,X_Z},
        {0x23,0,tiny|sign,half,sign,X_N|X_Z|X_UNFL|X_INEX|40},
        {0x20,0,one,0x4008000000000000ull,0x3fd5555555555555ull,X_INEX|8},
        {0,0,one,sign|1,sign,X_N|X_Z},
        {0,0,one,tiny,tiny,0},
        {0x62,0,one,one-24*tiny,one,X_INEX|8},
        {0x23,0,0x7fefffffffffffffull,one+tiny,0x7ff0000000000000ull,X_I|X_OVFL|X_INEX|72}
    };
    for(unsigned i=0;i<sizeof cases/sizeof *cases;i++) {
        put_word(pc,0xf200); put_word(pc+2,0x400|cases[i].op);
        for(unsigned path=0;path<2;path++) {
            cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700,.FPCR=cases[i].control};
            cpu.FP[0].u64=cases[i].a;
            cpu.FP[1].u64=cases[i].b;
            if(path) { cycles=0; step(); } else assert(persistent(1)==1);
            assert(cpu.PC==pc+4 && cpu.FP[0].u64==cases[i].want &&
                   cpu.FPSR==cases[i].flags && !cpu.FPValid);
        }
    }
    /* Indirect FMOVE.S, .D and .X cover guest memory encodings. */
    for(unsigned i=0;i<3;i++) {
        put_word(pc,0xf210);
        put_word(pc+2,i==0 ? 0x4400 : i==1 ? 0x5400 : 0x4800);
        unsigned size=i==0 ? 4 : i==1 ? 8 : 12;
        __builtin_memset(ram+pc+4,0,size);
        put_word(pc+4,i==2 ? 0x3fff : 0x8000);
        if(i==2) put_word(pc+8,0x8000);
        put_word(pc+size+2,1);
        cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700};
        cpu.A[0].u32=pc+4;
        cycles=0; step();
        assert(cpu.PC==pc+4 && cpu.FP[0].u64==(i==2 ? one : sign) &&
               cpu.FPSR==(i==2 ? 0 : (X_N|X_Z)) && !cpu.FPValid);
    }
    cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2700,.FPCR=X_INEX};
    cpu.FP[0].u64=one;
    cpu.FP[1].u64=ulp;
    put_word(pc,0xf200); put_word(pc+2,0x422);
    assert(!persistent(1) && cpu.PC==pc && !cpu.FPSR);
    cycles=0; step();
    assert(cpu.FPFrame==0xe000 && cpu.FP[0].u64==one && (cpu.FPSR&X_INEX));
    return sizeof cases/sizeof *cases+4;
}
#endif

static unsigned resident_fp_tests(void)
{
    enum { pc=0x10000 };
    unsigned total=0;
#ifdef HOST_FAST_FPU
    total+=fast_fp_tests();
#endif
    const unsigned ops[]={0,1,3,4,0x18,0x1a,0x20,0x22,0x23,0x28,0x38,0x3a,0x62,0x64};
    const uint64_t values[]={0,0x8000000000000000ull,0x3ff0000000000000ull,
        0xbfe0000000000000ull,0x7ff0000000000000ull,0x7ff8000000000001ull};
    for(unsigned i=0;i<sizeof ops/sizeof *ops+32;i++) for(unsigned j=0;j<8;j++) {
        bool branch=i>=sizeof ops/sizeof *ops;
        unsigned pred=i-sizeof ops/sizeof *ops;
        unsigned op=branch ? 0xf280|(pred&15)|((pred&16)<<2) : 0xf200;
        unsigned ext=branch ? (op&64 ? 0 : 10) : 0x400|ops[i];
        put_word(pc,op); put_word(pc+2,ext); put_word(pc+4,10);
        struct M68KState start={.PC=pc,.PCR=M060_PCR_RESET,.SR=0x2715,
            .FPActive=1,.FPFrame=0x6000,.FPIAR=42,.FPCR=(j&3)<<4,
            .FPSR=0x00420008|((j&1)?FPSR_N:0)|((j&2)?FPSR_Z:0)|((j&4)?FPSR_NAN:0)};
        start.FP[0].u64=0x4000000000000000ull;
        start.FP[1].u64=values[j%6];
        if(j>=6) {
            start.FPValid=2;
            start.FPSig[1]=0x8000000000000001ull;
            start.FPExp[1]=0x3fff;
        }
        cpu=start;
        unsigned ran=persistent(1);
        if(!ran) {
            assert(!__builtin_memcmp(&cpu,&start,sizeof start));
            assert(!branch && (j==3 || j>=6));
            continue;
        }
        struct M68KState actual=cpu;
        cpu=start;
        cycles=0;
        step();
        if(cpu.PC!=actual.PC || cpu.SR!=actual.SR || cpu.FPSR!=actual.FPSR ||
           cpu.FPIAR!=actual.FPIAR || cpu.FPFrame!=actual.FPFrame ||
           cpu.FPActive!=actual.FPActive || cpu.FPValid!=actual.FPValid ||
           __builtin_memcmp(cpu.FP,actual.FP,sizeof cpu.FP) ||
           __builtin_memcmp(cpu.FPSig,actual.FPSig,sizeof cpu.FPSig) ||
           __builtin_memcmp(cpu.FPExp,actual.FPExp,sizeof cpu.FPExp)) {
            fprintf(stderr,"FP mismatch %04x/%04x j=%u pc=%x/%x fpsr=%x/%x iar=%x/%x\n",
                    op,ext,j,cpu.PC,actual.PC,cpu.FPSR,actual.FPSR,cpu.FPIAR,actual.FPIAR);
            abort();
        }
        total++;
    }
    put_word(pc,0xf200); put_word(pc+2,0x420);
    cpu=(struct M68KState){.PC=pc,.PCR=M060_PCR_RESET,.FPCR=FPCR_DZ};
    cpu.FP[0].u64=0x3ff0000000000000ull;
    struct M68KState before=cpu;
    assert(!persistent(1) && !__builtin_memcmp(&cpu,&before,sizeof cpu));
    cpu.FPCR=0;
    cpu.FPFrame=0xe000;
    assert(!persistent(1));
    cpu.FPFrame=0;
    cpu.PCR|=1u<<M060_DFP_BIT;
    assert(!persistent(1));
    cpu=(struct M68KState){.SR=0x2700,.PCR=M060_PCR_RESET};
    return total;
}

static unsigned resident_memory_tests(void)
{
    enum { pc=0x10000, data=0x2100 };
    unsigned total=0;
    for(unsigned modes=0;modes<8;modes++) for(unsigned inc=0;inc<=9;inc++)
    for(unsigned val=0;val<4;val++) {
        unsigned n=inc==9 ? 4 : inc ? 3 : 2;
        unsigned d=(inc+val)&7,to=(modes>>2);
        put_word(pc,0x2010|(d<<9)|((modes&1)<<3));
        if(inc) put_word(pc+2,0x5080|((inc&7)<<9)|d);
        if(inc==9) put_word(pc+4,0x5280|d);
        put_word(pc+2*n-2,0x2080|(to<<9)|((modes&2)<<5)|d);
        uint32_t init[]={0,0xffffffff,0xfffffffe,0x7fffffff};
        struct M68KState start={.PC=pc,.PCR=M060_PCR_RESET,.SR=0x271f};
        start.A[0].u32=data;
        start.A[1].u32=data+8;
        cpu=start;
        uint8_t before[16]={0},after[16];
        store_data(before,4,init[val]);
        __builtin_memcpy(ram+data,before,16);
        uint64_t blocks=profile.memory_blocks+profile.ram_blocks;
        assert(!memory_block(load_data(ram+pc,2),ram+pc,n-1));
        assert(persistent(n)==n && profile.memory_blocks+profile.ram_blocks==blocks+1);
        struct M68KState actual=cpu;
        __builtin_memcpy(after,ram+data,16);
        __builtin_memcpy(ram+data,before,16);
        cpu=start;
        cycles=0;
        for(unsigned i=0;i<n;i++) step();
        assert(actual.PC==cpu.PC && actual.SR==cpu.SR &&
               !__builtin_memcmp(actual.A,cpu.A,sizeof cpu.A) &&
               !__builtin_memcmp(actual.D,cpu.D,sizeof cpu.D) &&
               !__builtin_memcmp(after,ram+data,16));
        total++;
    }
    put_word(pc,0x2018); put_word(pc+2,0x2280);
    cpu.PC=pc;
    cpu.A[0].u32=data;
    cpu.A[1].u32=0xdff000;
    assert(!memory_block(0x2018,ram+pc,2) && cpu.A[0].u32==data);
    return total;
}
