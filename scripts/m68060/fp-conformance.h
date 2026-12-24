/* SPDX-License-Identifier: MPL-2.0 */
static void operand_classes(void)
{
    typedef struct m060_real Real;
    const uint64_t j=UINT64_C(1)<<63, q=j>>1;
    const uint64_t sig[]={0,1,q,j,j|1,j|q};
    /* Cover both signs, every exponent and both explicit integer bits.
     * Exponent zero with J set is normal on Motorola extended hardware. */
    for(unsigned se=0;se<=65535;se++) {
        unsigned exp=se&32767;
        for(unsigned i=0;i<6;i++) {
            Real x={sig[i],se};
            bool unsupported=exp!=32767 && i<3 && (exp || i);
            assert(m060_unsupported(x)==unsupported);
            struct m060_result_fp r=m060_calculate(0,0xff00,(Real){0},x);
            bool snan=exp==32767 && (i==1 || i==4);
            assert(r.vector==(unsupported ? 55 : snan ? 54 : 0));
            assert(r.operand.se==se && r.operand.sig==sig[i]);
            if(!unsupported) {
                assert(r.value.se==se && r.value.sig==(sig[i]|(snan ? q : 0)));
                unsigned flags=(se&32768 ? X_N : 0);
                if(exp==32767) flags|=(i==0 || i==3) ? X_I : X_NAN;
                else if(!i) flags|=X_Z;
                if(snan) flags|=X_SNAN|128;
                assert(r.flags==flags);
            }
        }
    }
    puts("393216 extended encodings, FMOVE status and exception operands passed");
}

/* An enabled SNAN on FMOVE OUT is post-instruction. The destination
 * already contains the quieted, narrowed payload when vector 54 runs. */
static void snan_stores(void)
{
    const unsigned sizes[]={4,4,12,0,2,8,1};
    const uint64_t j=UINT64_C(1)<<63, q=j>>1;
    for(unsigned fmt=0;fmt<7;fmt++) if(sizes[fmt])
    for(unsigned sign=0;sign<2;sign++)
    for(unsigned bit=0;bit<62;bit++)
    for(unsigned enabled=0;enabled<2;enabled++) {
        strict_reset();
        unsigned size=sizes[fmt], se=0x7fff|(sign<<15);
        uint64_t sig=j|(UINT64_C(1)<<bit);
        put_real(0,se,sig);
        cpu.FPCR=enabled ? X_SNAN|X_OPERR : 0;
        cpu.FPSR=0x08420018;
        desc_write(0,0x2000+54*4,0x6800);
        __builtin_memset(physical_ram+0x8000,0xa5,16);
        fp_step(0xf218,0x6000|(fmt<<10));
        assert(cpu.A[0].u32==0x8000+size && cpu.FPIAR==0x4000);
        assert(cpu.PC==(enabled ? 0x6800 : 0x4004));
        assert(physical_ram[0x8000+size]==0xa5 && cpu.FPSig[0]==sig);
        bool integer=fmt==0 || fmt==4 || fmt==6;
        assert(cpu.FPSR==(0x08424098u|(integer ? X_OPERR : 0)));
        if(enabled) {
            assert(peek32(0xfff6)==0x4004 && peek32(0xfffa)>>16==0x30d8);
            assert(peek32(0xfffc)==0x8000 && cpu.FPFrame==0xe000);
            assert(cpu.FPException[0]==((se<<16)|0xe006));
            assert(cpu.FPException[1]==sig>>32 && cpu.FPException[2]==(uint32_t)sig);
        }
        sig|=q;
        uint64_t actual=0;
        for(unsigned i=size>8 ? 4 : 0;i<size;i++) actual=actual*256+physical_ram[0x8000+i];
        if(integer) assert(actual==sig>>(64-8*size));
        else if(fmt==2) assert(peek32(0x8000)==se<<16 && actual==sig);
        else if(fmt==1) assert(actual==((sign<<31)|0x7f800000u|((sig&~j)>>40)));
        else assert(actual==(((uint64_t)sign<<63)|UINT64_C(0x7ff0000000000000)|((sig&~j)>>11)));
    }
    puts("1488 FMOVE OUT SNAN stores, accrued flags and format-3 frames passed");
}

static void fp_priority(void)
{
    /* Reserved address modes must trap before a data access. */
    for(unsigned fmt=0;fmt<7;fmt++) if(fmt!=3)
    for(unsigned ea=8;ea<16;ea++) for(unsigned store=0;store<2;store++) {
        strict_reset();
        desc_write(0,0x2010,0x6400);
        cpu.FPCR=0xff00;
        put_real(0,0x7fff,1);
        fp_step(0xf200|ea,(store ? 0x6000 : 0x4000)|(fmt<<10));
        assert(cpu.PC==0x6400 && peek32(0xfffa)==0x4000 && peek32(0xfffe)>>16==16);
        assert(!test_exec.fslw && cpu.FPSig[0]==1);
    }
    /* A rejected memory write takes priority over a post-store trap.
     * Repair the address and retry through the emitted RTE. */
    strict_reset();
    cpu.A[0].u32=sizeof physical_ram;
    cpu.FPCR=X_SNAN;
    cpu.FPSR=0x808;
    put_real(0,0x7fff,1);
    desc_write(0,0x2008,0x6600);
    desc_write(0,0x2000+54*4,0x6800);
    fp_step(0xf218,0x6400);
    assert(cpu.PC==0x6600 && cpu.FPSR==0x808 && cpu.FPIAR==0 && !cpu.FPFrame);
    assert(cpu.A[0].u32==sizeof physical_ram && peek32(0xfff8)==sizeof physical_ram);
    assert(peek32(0xfffc)==0x00850010);
    mapped_run(mmu_rte);
    assert(cpu.PC==0x4000);
    cpu.A[0].u32=0x8000;
    fp_step(0xf218,0x6400);
    assert(cpu.PC==0x6800 && cpu.A[0].u32==0x8004 && peek32(0x8000)==0x7fc00000);
    puts("96 illegal FP address modes and access error before post-store exception passed");
}
