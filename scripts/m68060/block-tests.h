/* SPDX-License-Identifier: MPL-2.0 */
static void put_word(unsigned a,unsigned word)
{
    ram[a]=word>>8;
    ram[a+1]=word;
}

/* Build an actual native branch into a faultable final instruction.
 * The standalone fixture gets its checkpoint by executing just the
 * register prefix once with the single-step engine. Never replay I/O. */
static void linked_exit(unsigned pc,unsigned code,unsigned op)
{
    struct m060_exec *e=&host_exec;
    struct M68KState start=cpu;
    start.PC=pc;
    start.D[0].u32=0xdeadbeef;
    cpu=start;
    unsigned mode=mode_blocks;
    mode_blocks=0;
    for(unsigned i=0;i<4;i++) step();
    mode_blocks=mode;
    assert(cpu.PC==pc+8 && cpu.D[0].u32==5);
    m060_begin(e,&cpu);
    unsigned bytes;
    assert(m060_fetch(e,&bytes,M68K_GetINSNLength) && bytes==2 && e->op==op);
    /* Keep the terminal instruction's checkpoint for gateway rollback. */
    struct m060_slot entry={.code=jit+SLOTS*WORDS};
    regions[0].bytes=0;
    dest=entry.code;
    e->pc=pc;
    __builtin_memcpy(e->image,ram+code,8);
    link_words=WORDS/2;
    coalesce=1;
    block("mmu_prefix",NULL,4);
    coalesce=link_words=0;
    e->pc=pc+8;
    __builtin_memset(e->image,0,sizeof e->image);
    __builtin_memcpy(e->image,ram+code+8,2);
    dest+=WORDS/2;
    block("mmu_tail",NULL,1);
    cpu=start;
    execute(&entry);
    assert(cpu.D[0].u32==5 && (e->fslw || e->exception));
    assert(m060_finish(e));
    m060_compiling=false;
}

/* Bare 060 fixture with separate logical and physical addresses. Execute
 * a linked prefix, change its target, then take IRQ and fault exits. */
static void block_tests(unsigned p)
{
    const unsigned pc=p+256, code=5*p+256, sp=5*p-64, stack=11*p-64;
    cpu=(struct M68KState){.PC=pc,.TCR=p==4096 ? 0x8000 : 0xc000,
                          .SRP=0x200,.URP=0x200,.SR=SR_S,.PCR=M060_PCR_RESET};
    cpu.A[7].u32=cpu.ISP.u32=sp;
    descriptor_write(NULL,0x200,0x602);
    descriptor_write(NULL,0x600,0x802);
    descriptor_write(NULL,0x800,8*p+1);
    descriptor_write(NULL,0x804,5*p+1);
    descriptor_write(NULL,0x808,6*p+1);
    descriptor_write(NULL,0x80c,9*p+5);
    descriptor_write(NULL,0x810,10*p+1);
    descriptor_write(NULL,8*p+8,pc+64);
    descriptor_write(NULL,8*p+0x6c,pc+64);
    descriptor_write(NULL,8*p+0x80,pc+64);
    put_word(code+64,0x4e73); /* RTE */
    unsigned ops[]={0x7001,0x5280,0x5280,0x5280,0x20c0,0x4e40};
    for(unsigned i=0;i<6;i++) put_word(code+2*i,ops[i]);
    unsigned initial=links, old=rebuilt;
    for(unsigned i=0;i<3;i++) {
        cpu.PC=pc;
        cycles=0;
        if(i==2) put_word(code+6,0x5480); /* ADDQ #2 in linked destination */
        step();
        assert(cpu.PC==pc+8 && cpu.D[0].u32==4+(i==2));
    }
    assert(links==initial+3 && rebuilt==old+1);
    /* A split MOVE.L must preserve the retired prefix, fault at the
     * store and update the postincrement register only on retry. */
    cpu.A[0].u32=3*p-1;
    ram[7*p-1]=0xab;
    linked_exit(pc,code,0x20c0);
    assert(cpu.PC==pc+64 && cpu.A[7].u32==sp-16 && cpu.D[0].u32==5);
    assert(be(ram+stack-14)==pc+8 && be(ram+stack-8)==3*p-1);
    assert(be(ram+stack-4)==0x08850080 && ram[7*p-1]==0xab && cpu.A[0].u32==3*p-1);
    descriptor_write(NULL,0x80c,9*p+1);
    m060_flush(&host_exec.mmu,true,true,0,false);
    step();
    assert(cpu.PC==pc+8);
    step();
    assert(cpu.PC==pc+10 && cpu.A[0].u32==3*p+3 && !ram[7*p-1] && ram[9*p+2]==5);
    step(); /* TRAP #0 */
    assert(cpu.PC==pc+64 && be(ram+stack-6)==pc+12);
    step();
    assert(cpu.PC==pc+12 && cpu.A[7].u32==sp);
    put_word(code+8,0x4e40);
    linked_exit(pc,code,0x4e40);
    assert(cpu.PC==pc+64 && be(ram+stack-6)==pc+10);
    step();
    assert(cpu.PC==pc+10 && cpu.A[7].u32==sp);
    put_word(code+8,0x20c0);
    for(unsigned cut=1;cut<=4;cut++) {
        cpu.PC=pc;
        cycles=5-cut-1; /* next CIA event bounds this region */
        step();
        assert(cpu.PC==pc+cut*2);
        m060_begin(&host_exec,&cpu);
        assert(m060_interrupt(&host_exec,3) && cpu.PC==pc+64);
        assert(be(ram+stack-6)==pc+cut*2);
        step();
        assert(cpu.PC==pc+cut*2);
        while(cpu.PC<pc+8) step();
        assert(cpu.PC==pc+8 && cpu.D[0].u32==5);
    }
    /* Deterministic flags, carry chains, dependencies and link changes. */
    unsigned seed=68060;
    unsigned alu[]={0x2000,0x8080,0x9080,0xb080,0xb180,0xc080,0xd080,0x5080,0x5180};
    for(unsigned i=0;i<4096;i++) {
        for(unsigned j=0;j<4;j++) {
            seed=1664525*seed+1013904223;
            put_word(code+2*j,alu[seed%9]|((seed>>12)&0xe07));
            cpu.D[j].u32=seed;
        }
        cpu.SR=SR_S|(i&31);
        cpu.PC=pc;
        cycles=0;
        step();
        assert(cpu.PC==pc+8);
    }
    /* Trace takes precedence over an pending AGA level 3
     * request. The first handler instruction must run alone even if a
     * longer native region would fit before the next scheduler tick. */
    cpu.PC=pc;
    cpu.SR=SR_S|SR_T1;
    descriptor_write(NULL,8*p+36,pc+80);
    put_word(code+80,0x7207);
    put_word(code+82,0x7408);
    put_word(code+84,0x7609);
    put_word(code+86,0x4e73);
    step();
    assert(cpu.PC==pc+80 && host_exec.inhibit_irq && cpu.A[7].u32==sp-12);
    aga_custom_wput(aga,0x9a,0xc010);
    aga_custom_wput(aga,0x9c,0x8010);
    assert(aga_get_ipl(aga)==3);
    cycles=0;
    step();
    assert(cpu.PC==pc+82 && cpu.D[1].u32==7 && !host_exec.inhibit_irq);
    step();
    assert(cpu.PC==pc+64 && be(ram+stack-18)==pc+82);
    aga_custom_wput(aga,0x9c,0x0010);
    aga_custom_wput(aga,0x9a,0x4010);
    step();
    assert(cpu.PC==pc+82 && cpu.A[7].u32==sp-12);
    step();
    if(cpu.PC==pc+84) step();
    assert(cpu.PC==pc+86 && cpu.D[2].u32==8 && cpu.D[3].u32==9);
    step();
    assert(cpu.PC==pc+2 && cpu.A[7].u32==sp && (cpu.SR&SR_T1));
    /* IRQ vector on an unmapped page, access-error vector still visible. */
    cpu.SR=SR_S;
    cpu.VBR=3*p-64;
    descriptor_write(NULL,7*p-56,pc+64);
    descriptor_write(NULL,0x80c,0);
    m060_flush(&host_exec.mmu,true,true,0,false);
    aga_custom_wput(aga,0x9a,0xc010);
    aga_custom_wput(aga,0x9c,0x8010);
    step();
    assert(cpu.PC==pc+64 && cpu.A[7].u32==sp-16);
    assert(be(ram+stack-8)==3*p+44 && be(ram+stack-4)==0x01050200);
    aga_custom_wput(aga,0x9c,0x0010);
    aga_custom_wput(aga,0x9a,0x4010);
    step();
    assert(cpu.PC==pc+2 && cpu.A[7].u32==sp);
    cpu.VBR=0;
    printf("%u-byte pages: linked JIT, self-modification, IRQ, trap, protection and RTE passed\n",p);
}
