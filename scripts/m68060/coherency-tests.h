/* SPDX-License-Identifier: MPL-2.0 */
/* Run actual generated code after a writer has changed Chip RAM. Never
 * tell the translator which bytes the chipset has changed. */
static void blit_word(unsigned address,unsigned word)
{
    unsigned src=0x1f0000;
    put_word(src,word);
    unsigned count=aga_blit_count(aga);
    aga_custom_wput(aga,0x96,0x8240); /* master and blitter */
    aga_custom_wput(aga,0x40,0x09f0); /* A -> D */
    aga_custom_wput(aga,0x42,0);
    aga_custom_wput(aga,0x44,0xffff);
    aga_custom_wput(aga,0x46,0xffff);
    aga_custom_wput(aga,0x50,src>>16);
    aga_custom_wput(aga,0x52,src);
    aga_custom_wput(aga,0x54,address>>16);
    aga_custom_wput(aga,0x56,address);
    aga_custom_wput(aga,0x58,65);
    assert(aga_blit_count(aga)==count+1 && be(ram+address)>>16==word);
    aga_blit_complete(aga);
}

static void disk_patch(unsigned address)
{
    static const uint8_t blank[901120];
    assert(!aga_disk_insert(aga,0,blank,sizeof blank,1));
    aga_disk_cia_prb(aga,0xff);
    aga_disk_cia_prb(aga,0x77);
    assert(aga_disk_active(aga));
    aga_custom_wput(aga,0x96,0x8210);
    aga_custom_wput(aga,0x20,address>>16);
    aga_custom_wput(aga,0x22,address);
    aga_custom_wput(aga,0x24,0x8002);
    aga_custom_wput(aga,0x24,0x8002);
    aga_run_cycles(aga,4096);
    /* First two words of the synthetic track's MFM preamble. */
    assert(be(ram+address)==0xaaaaaaaa);
    aga_disk_cia_prb(aga,0xff);
    aga_disk_eject(aga,0);
}

static void run_at(unsigned pc)
{
    cycles=0;
    cpu.PC=pc;
    step();
}

/* Compile a store together with the instruction it will replace, as
 * the identity translator can do before MMULib enables translation. */
static void patch_next(unsigned pc,unsigned pa)
{
    struct m060_exec *e=&host_exec;
    unsigned index=(pc>>1)%SLOTS;
    struct m060_slot entry={.code=jit+index*WORDS};
    slots[index].bytes=0;
    const unsigned ops[]={0x3086,0x31c6,0x33c6,0x20c6};
    for(unsigned k=0;k<4;k++) {
        unsigned size=k==1 ? 4 : k==2 ? 6 : 2;
        bool pair=k==3;
        cpu.PC=pc;
        cpu.SR=SR_S|31;
        cpu.D[0].u32=0;
        cpu.D[6].u32=pair ? 0x70094e71 : 0x7009;
        cpu.A[0].u32=pc+size;
        put_word(pa,ops[k]);
        if(k==1) put_word(pa+2,pc+size);
        if(k==2) descriptor_write(NULL,pa+2,pc+size);
        /* Two postincrement stores would be eligible for STP fusion. */
        put_word(pa+size,pair ? 0x20c7 : 0x7001);
        put_word(pa+size+2,0x4e71);
        descriptor_write(NULL,pa+size+4,0xcafebabe);
        m060_begin(e,&cpu);
        e->op=ops[k];
        e->fetched=size+2;
        assert(m060_operand(e,pc,e->image,size+2,M060_FETCH));
        dest=entry.code;
        block("mmu_patch",NULL,size/2+1);
        execute(&entry);
        assert(m060_finish(e) && be(ram+pa+size)>>16==0x7009);
        assert(cpu.PC==pc+size && !cpu.D[0].u32 && cpu.SR==(SR_S|16));
        assert(cpu.A[0].u32==pc+size+4*pair);
        assert(be(ram+pa+size+4)==0xcafebabe);
        run_at(pc+size);
        assert(cpu.PC==pc+size+2 && cpu.D[0].u32==9);
    }
}

static void coherency_tests(unsigned p)
{
    aga_reset(aga);
    const unsigned off=0x10c, pc=p+off, pa=5*p+off, alias=2*p+off;
    const unsigned writer=p+0x400, physical=5*p+0x400;
    cpu=(struct M68KState){.SR=SR_S,.PCR=M060_PCR_RESET,.URP=0x200,.SRP=0x200,
                           .TCR=p==4096 ? 0x8000 : 0xc000};
    cpu.A[7].u32=cpu.ISP.u32=5*p-64;
    descriptor_write(NULL,0x200,0x602);
    descriptor_write(NULL,0x600,0x802);
    descriptor_write(NULL,0x804,5*p+1);
    descriptor_write(NULL,0x808,5*p+1);
    descriptor_write(NULL,0x80c,7*p+1);
    descriptor_write(NULL,0x810,10*p+1);
    m060_flush(&host_exec.mmu,true,true,0,false);
    patch_next(p+0x204,5*p+0x204);
    struct m060_slot *link=&regions[(pc>>1)%SLOTS];
    put_word(physical,0x3086); /* MOVE.W D6,(A0) */
    uint32_t expected[]={1,2,3,4};
    for(unsigned i=0;i<4;i++) put_word(pa+2*i,0x7000+512*i+expected[i]);
    put_word(pa+8,0x4e71);
    run_at(pc);
    assert(cpu.PC==pc+8 && link->bytes==8);
    unsigned seed=68060+p, before=rebuilt, initial=links;
    for(unsigned i=0;i<2048;i++) {
        seed=1664525*seed+1013904223;
        unsigned pos=(i>>1)&3, value=seed>>24;
        if((uint8_t)expected[pos]==value) value^=1;
        unsigned op=0x7000+512*pos+value;
        if(i&1) blit_word(pa+pos*2,op);
        else {
            cpu.A[0].u32=alias+pos*2;
            cpu.D[6].u32=op;
            run_at(writer);
            assert(cpu.PC==writer+2 && be(ram+pa+pos*2)>>16==op);
        }
        expected[pos]=(int8_t)value;
        /* Poison the live registers before both the miss and the hit. */
        for(unsigned pass=0;pass<2;pass++) {
            for(unsigned j=0;j<4;j++) cpu.D[j].u32=~expected[j];
            run_at(pc);
            assert(cpu.PC==pc+8 && rebuilt==before+i+1);
            for(unsigned j=0;j<4;j++) assert(cpu.D[j].u32==expected[j]);
            assert((cpu.SR&15)==(expected[3]>>31 ? 8 : !expected[3] ? 4 : 0));
        }
    }
    assert(links==initial+4096);

    /* Same virtual code, identical bytes, different backing. A physical
     * CINV on the old second line must spare the new link. */
    unsigned newpa=6*p+off;
    __builtin_memcpy(ram+newpa,ram+pa,10);
    descriptor_write(NULL,0x804,6*p+1);
    m060_flush(&host_exec.mmu,false,true,pc,true);
    run_at(pc);
    assert(rebuilt==before+2048 && link->lines[1]==newpa+4);
    put_word(6*p+0x400,0xf488);
    cpu.A[0].u32=pa+4;
    run_at(writer);
    assert(link->bytes==8);
    cpu.A[0].u32=newpa+4;
    run_at(writer);
    assert(!link->bytes);
    run_at(pc);
    assert(link->bytes==8);
    put_word(6*p+0x400,0xf490);
    run_at(writer);
    assert(!link->bytes);
    run_at(pc);
    put_word(6*p+0x400,0xf498);
    run_at(writer);
    assert(!link->bytes);

    /* Patch only the extension of MOVE.L #imm,D0 across two pages. */
    unsigned end=2*p-2;
    put_word(7*p-2,0x203c);
    descriptor_write(NULL,5*p,0x12345678);
    run_at(end);
    assert(cpu.PC==end+6 && cpu.D[0].u32==0x12345678);
    blit_word(5*p+2,0xbeef);
    run_at(end);
    assert(cpu.D[0].u32==0x1234beef);
    /* Alternate halves, including restoration of the original bytes.
     * Reuse each translation once before the next DMA change. */
    unsigned want=0x1234beef;
    for(unsigned i=0;i<128;i++) {
        unsigned value=(i&2) ? 0x1234beef : 0x7654abcd;
        unsigned address=5*p+(i&1)*2;
        blit_word(address,(i&1) ? value&65535 : value>>16);
        unsigned mask=(i&1) ? 0xffff : 0xffff0000;
        want=(want & ~mask) | (value & mask);
        for(unsigned repeat=0;repeat<2;repeat++) {
            run_at(end);
            assert(cpu.PC==end+6 && cpu.D[0].u32==want);
        }
    }
    disk_patch(5*p);
    run_at(end);
    assert(cpu.PC==end+6 && cpu.D[0].u32==0xaaaaaaaa);
    blit_word(7*p-2,0x7009);
    run_at(end);
    assert(cpu.PC==end+2 && cpu.D[0].u32==9);
    aga_reset(aga);
    printf("%u-byte pages: CPU aliases, blitter, disk DMA, linked code and cache scopes passed\n",p);
}
