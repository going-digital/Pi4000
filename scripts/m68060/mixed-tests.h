/* SPDX-License-Identifier: MPL-2.0 */
static void prime_mixed(unsigned pc)
{
    fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)]=(struct fused_block){.pc=pc,.hits=8};
}

static unsigned mixed_tests(void)
{
    enum { pc=0x19000 };
    unsigned count=0;
    /* Check the actual number of guest instructions retired, including
     * short branch arms and DBcc's no-decrement exit. */
    for(unsigned db=0;db<2;db++) for(unsigned cc=db?1:2;cc<16;cc++)
    for(unsigned sub=0;sub<=1;sub++) for(unsigned i=0;i<8;i++) {
        if(!sub && (cc==2 || cc==3)) continue;
        put_word(pc,0x5282);
        put_word(pc+2,sub ? 0x9881 : 0xd881);
        put_word(pc+4,(db ? 0x50cb : 0x60fa)|(cc<<8));
        put_word(pc+6,0xfffa);
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
        cpu.D[1].u32=i&1 ? 1 : 0x80000000u;
        cpu.D[3].u32=0x12340000u+(i&3);
        cpu.D[4].u32=i&4 ? 0xffffffffu : i>>1;
        struct M68KState start=cpu;
        prime_mixed(pc);
        unsigned n=fused_run(pc,ram+pc,17);
        assert(n>=3 && n<=17);
        struct M68KState actual=cpu;
        cpu=start;
        for(unsigned j=0;j<n;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR && !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D));
        count++;
    }
    for(unsigned i=0;i<32;i++) {
        unsigned words[]={0x0803,i&3,i&4 ? 0x6604 : 0x6704,0x5284,0x6002,0x5484,0x5383,0x66f0};
        for(unsigned j=0;j<8;j++) put_word(pc+j*2,words[j]);
        cpu=(struct M68KState){.PC=pc,.SR=0x2700,.PCR=M060_PCR_RESET};
        cpu.D[3].u32=i+1;
        struct M68KState start=cpu;
        prime_mixed(pc);
        unsigned n=fused_run(pc,ram+pc,53);
        assert(n>=5 && n<=53);
        struct M68KState actual=cpu;
        cpu=start;
        for(unsigned j=0;j<n;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR && !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D));
        count++;
    }
    for(unsigned bank=0;bank<2;bank++) for(unsigned mode=2;mode<=6;mode++)
    for(unsigned line=1;line<=3;line++) for(unsigned reg=0;reg<8;reg++) {
        unsigned d=(reg+1)&7;
        uint32_t addr=bank ? 0x08003000 : 0x3000;
        uint8_t *p=resident_bytes(addr-32,64,true),before[64],after[64];
        assert(p);
        for(unsigned j=0;j<64;j++) before[j]=j*23+reg;
        __builtin_memcpy(p,before,64);
        unsigned offset=0;
        put_word(pc,(line<<12)|(d<<9)|(mode<<3)|reg); offset+=2;
        if(mode>=5) { put_word(pc+offset,mode==5 ? 0xfff8 : (reg<<12)|0x08fc); offset+=2; }
        put_word(pc+offset,0x5280|d); offset+=2;
        put_word(pc+offset,(line<<12)|(reg<<9)|(mode<<6)|d); offset+=2;
        if(mode>=5) { put_word(pc+offset,mode==5 ? 8 : (reg<<12)|0x0804); offset+=2; }
        cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
        cpu.A[reg].u32=addr;
        cpu.D[reg].u32=4;
        cpu.D[d].u32=0xabcdef00;
        struct M68KState start=cpu;
        prime_mixed(pc);
        assert(fused_run(pc,ram+pc,3)==3 && cpu.PC==pc+offset);
        struct M68KState actual=cpu;
        __builtin_memcpy(after,p,64);
        __builtin_memcpy(p,before,64);
        cpu=start;
        for(unsigned j=0;j<3;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR &&
               !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D) &&
               !__builtin_memcmp(cpu.A,actual.A,sizeof cpu.A) && !__builtin_memcmp(after,p,64));
        count++;
    }
    put_word(pc,0x2010); put_word(pc+2,0x5280); put_word(pc+4,0x2080);
    prime_mixed(pc);
    unsigned bad[]={pc,0xdff000,ROM,0x3001,RAM-2,0x08000000+fast_size};
    for(unsigned i=0;i<sizeof bad/sizeof *bad;i++) {
        cpu=(struct M68KState){.PC=pc,.SR=0x2700,.PCR=M060_PCR_RESET};
        cpu.A[0].u32=bad[i];
        struct M68KState start=cpu;
        assert(!fused_run(pc,ram+pc,3) && !__builtin_memcmp(&start,&cpu,sizeof cpu));
        count++;
    }
    /* Two bases, including A7 predecrement/postincrement. A bad
     * second address must not leave the first store visible. */
    put_word(pc,0x2f00); put_word(pc+2,0x2218); put_word(pc+4,0x241f);
    prime_mixed(pc);
    cpu=(struct M68KState){.PC=pc,.SR=0x271f,.PCR=M060_PCR_RESET};
    cpu.D[0].u32=0x81234567;
    cpu.A[7].u32=0x4404;
    cpu.A[0].u32=0xdff000;
    put_word(0x4400,0x1234); put_word(0x4402,0x5678);
    struct M68KState saved=cpu;
    assert(!fused_run(pc,ram+pc,3) && be(ram+0x4400)==0x12345678 &&
           !__builtin_memcmp(&cpu,&saved,sizeof cpu));
    cpu.A[0].u32=0x4400;
    assert(fused_run(pc,ram+pc,3)==3 && cpu.A[7].u32==0x4404 && cpu.A[0].u32==0x4404 &&
           cpu.D[1].u32==0x81234567 && cpu.D[2].u32==0x81234567 && cpu.SR==0x2718);
    count+=2;
    for(unsigned reg=0;reg<2;reg++) {
        put_word(pc,0x2f00); put_word(pc+2,0x201f|(reg<<9)); put_word(pc+4,0x5281);
        prime_mixed(pc);
        cpu=saved;
        cpu.D[1].u32=41;
        assert(fused_run(pc,ram+pc,3)==3 && cpu.A[7].u32==0x4404 &&
               cpu.D[1].u32==(reg ? 0x81234568 : 42) && be(ram+0x4400)==0x81234567);
        count++;
    }
    /* Jump forward then back, carrying Dn and X across both edges. */
    unsigned trace_words[]={0x70f0,0x6008,0x8280,0xb181,0x2401,0x4a82,0x720f,0x6000,0xfff4};
    for(unsigned i=0;i<9;i++) put_word(pc+2*i,trace_words[i]);
    prime_mixed(pc);
    cpu=saved;
    assert(fused_run(pc,ram+pc,8)==8 && cpu.PC==pc+12 && cpu.D[2].u32==15 && cpu.SR==0x2710);
    cpu=saved;
    put_word(pc+4,0xc280);
    assert(!fused_run(pc,ram+pc,8) && !__builtin_memcmp(&cpu,&saved,sizeof cpu));
    count+=2;
    unsigned seeds[]={0,1,7,8,0x80000000,0x80000006,0xffffffff};
    put_word(pc,0x5081); put_word(pc+2,0x5782); put_word(pc+4,0x5383); put_word(pc+6,0x66f8);
    prime_mixed(pc);
    for(unsigned i=0;i<sizeof seeds/sizeof *seeds;i++) {
        cpu=saved;
        cpu.D[3].u32=seeds[i];
        struct M68KState start=cpu;
        unsigned n=fused_run(pc,ram+pc,29);
        assert(n==(i==1 ? 4 : 28));
        struct M68KState actual=cpu;
        cpu=start;
        for(unsigned j=0;j<n;j++) { cycles=0; step(); }
        assert(cpu.PC==actual.PC && cpu.SR==actual.SR && !__builtin_memcmp(cpu.D,actual.D,sizeof cpu.D));
        count++;
    }
    /* One tick before timer expiry blocks extension. A safe intervening
     * tick advances the timer exactly once and accounts fractional credit. */
    put_word(pc,0x5280); put_word(pc+2,0x5381); put_word(pc+4,0x66fa);
    prime_mixed(pc);
    cpu=(struct M68KState){.PC=pc,.SR=0x2700,.PCR=M060_PCR_RESET};
    cpu.D[1].u32=10;
    assert(fused_compile(&fused[((pc>>1)^(pc>>12))&(FUSED_SLOTS-1)],ram+pc,3));
    resident=true;
    cycles=4; span=1; credit=1; quota=20; fraction=4;
    cia[0][14]=1; timer[0][0]=1;
    assert(!fused_run(pc,ram+pc,1) && !extra_window());
    timer[0][0]=2;
    assert(extra_window()==3 && fused_run(pc,ram+pc,1)==3);
    assert(timer[0][0]==1 && cycles==5 && span==3 && credit==5 && !fraction);
    assert(!extra_window());
    resident=false;
    cia[0][14]=0; timer[0][0]=0;
    cycles=span=credit=fraction=0; quota=16;
    cpu=(struct M68KState){.SR=0x2700,.PCR=M060_PCR_RESET};
    return count+2;
}
