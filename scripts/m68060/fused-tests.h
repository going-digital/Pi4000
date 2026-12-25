/* SPDX-License-Identifier: MPL-2.0 */
static unsigned fused_tests(void)
{
    enum { pc=0x18000 };
    unsigned total=0;
    for(unsigned i=0;i<128;i++) {
        unsigned d=i&7,s=(d+1)&7,iter=1+(i%6);
        unsigned ops[]={0x22,0x28,0x23,0x20,0,0x18,0x1a,0x22};
        unsigned kind=ops[(i>>3)&7];
        uint16_t seq[]={0xf200,(s<<10)|(d<<7)|kind,0xf280,0,
                        0xf200,(d<<10)|(s<<7),0x5387,0x66f0};
        for(unsigned k=0;k<8;k++) put_word(pc+2*k,seq[k]);
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET,.FPSR=0x00420010};
        cpu.FPCR=(i&64) ? 0x80 : 0;
        cpu.D[7].u32=iter;
        cpu.FP[d].d=1.25;
        cpu.FP[s].d=i&64 ? -3.0 : 3.0;
        struct M68KState start=cpu;
        struct fused_block *b=&fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)];
        *b=(struct fused_block){.pc=pc,.hits=8};
        unsigned n=fused_run(pc,ram+pc,19);
        assert(n==5*(iter>3 ? 3 : iter));
        struct M68KState actual=cpu;
        cpu=start;
        for(unsigned j=0;j<n;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR && cpu.FPSR==actual.FPSR &&
               cpu.FPIAR==actual.FPIAR && cpu.FPFrame==actual.FPFrame &&
               cpu.FPActive==actual.FPActive && !__builtin_memcmp(cpu.FP,actual.FP,sizeof cpu.FP) &&
               !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D));
        cpu=start;
        assert(!fused_run(pc,ram+pc,4));
        cpu.FPFrame=0xe000;
        assert(!fused_run(pc,ram+pc,10));
        cpu=start;
        cpu.FPCR=X_INEX;
        assert(!fused_run(pc,ram+pc,10));
        cpu=start;
        if(kind==0x20) {
            cpu.FP[s].d=0;
            struct M68KState saved=cpu;
            assert(!fused_run(pc,ram+pc,10) && !__builtin_memcmp(&cpu,&saved,sizeof cpu));
        }
        put_word(pc+12,0x5287);
        assert(!fused_run(pc,ram+pc,10));
        total++;
    }
    /* Exercise all D registers and the maximum block length, including
     * carry, borrow, signed overflow and both conditional exits. */
    for(unsigned i=0;i<64;i++) {
        unsigned d=i&7;
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
        for(unsigned k=0;k<8;k++) cpu.D[k].u32=(i*0x1234567u)^(k*0xabcd123u);
        for(unsigned k=0;k<30;k++) {
            unsigned op=k%3==0 ? 0xe198 : k%3==1 ? 0xd080 : 0x9080;
            put_word(pc+2*k,op|(k&7));
        }
        put_word(pc+60,(i&8 ? 0x5280 : 0x5380)|d);
        put_word(pc+62,i&16 ? 0x67c0 : 0x66c0);
        if(d) cpu.D[d].u32=i&32 ? 0x80000000u : 0xffffffffu;
        struct M68KState start=cpu;
        fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)]=(struct fused_block){.pc=pc,.hits=8};
        unsigned n=fused_run(pc,ram+pc,64);
        assert(n==32 || n==64);
        struct M68KState actual=cpu;
        cpu=start;
        for(unsigned j=0;j<n;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR &&
               !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D));
        total++;
    }
    for(unsigned i=0;i<32;i++) {
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
        put_word(pc,0x0800|(i&7)); put_word(pc+2,i);
        put_word(pc+4,i&8 ? 0x66fa : 0x6704);
        cpu.D[i&7].u32=i&16 ? 1u<<i : 0;
        struct M68KState start=cpu;
        assert(persistent(2)==2);
        struct M68KState actual=cpu;
        cpu=start;
        cycles=0; step(); cycles=0; step();
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR);
        total++;
    }
    cpu=(struct M68KState){.SR=0x2700,.PCR=M060_PCR_RESET};
    /* First/last iteration, partial budgets and replay on division by zero. */
    for(unsigned i=0;i<40;i++) {
        put_word(pc,0xf200); put_word(pc+2,0x400+(unsigned[]){0x22,0x28,0x23,0x20}[i%4]);
        put_word(pc+4,0x5382); put_word(pc+6,0x66f8);
        struct fused_block *b=&fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)];
        *b=(struct fused_block){.pc=pc,.hits=8};
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET,.FPCR=i&4 ? 128 : 0};
        cpu.D[2].u32=i/4;
        cpu.FP[0].d=1.25;
        cpu.FP[1].d=i==39 ? 0.0 : 1.1;
        struct M68KState start=cpu;
        unsigned n=fused_run(pc,ram+pc,17);
        assert(b->fp_counter==3);
        if(i==39) assert(!n && !__builtin_memcmp(&cpu,&start,sizeof cpu));
        else {
            assert(n==3*((i/4 && i/4<5) ? i/4 : 5));
            struct M68KState actual=cpu;
            cpu=start;
            for(unsigned j=0;j<n;j++) { cycles=0; step(); }
            assert(cpu.PC==actual.PC && cpu.SR==actual.SR && cpu.FPSR==actual.FPSR &&
                   cpu.FPIAR==actual.FPIAR && cpu.D[2].u32==actual.D[2].u32 &&
                   cpu.FP[0].u64==actual.FP[0].u64);
        }
        total++;
    }
    cpu=(struct M68KState){.SR=0x2700,.PCR=M060_PCR_RESET};
    return total;
}
