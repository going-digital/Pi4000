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

#include "m060_block.h"
/* Exercise the kernel prefix selector on translated, nonidentity code
 * with the native host emitter. A cached block must never serve a trace
 * or an instruction whose newly modified suffix could now trap. */
static void kernel_prefix(unsigned pc,unsigned code,unsigned page)
{
    struct M68KState saved=cpu;
    struct m060_slot *s=&slots[(pc>>1)%SLOTS];
    s->bytes=0;
    for(unsigned i=0;i<6;i++) {
        cpu=saved;
        if(i==2) put_word(code+6,0x5480);
        if(i==3) put_word(code+6,0x4e40);
        if(i==4) put_word(code+6,0x5280);
        m060_begin(&host_exec,&cpu);
        host_exec.block_words=i==5 ? 1 : m060_block_limit(pc,0);
        m060_compiling=true;
        published_now=false;
        assert(m060_dispatch(&host_exec,s,M68K_GetINSNLength,publish));
        unsigned count=i==5 ? 1 : i==3 ? 3 : 4;
        assert(s->bytes==2*count && s->block==(count>1));
        assert(published_now==(i!=1));
        assert(s->lines[0]==(code&~15u));
        execute(s);
        assert(m060_finish(&host_exec));
        assert(cpu.PC==pc+2*count && cpu.D[0].u32==count+(i==2));
        if(i==4) {
            /* The first faultable instruction starts a fresh checkpoint.
             * A protected second page cannot cause a partial split write. */
            cpu.A[0].u32=3*page-1;
            ram[7*page-1]=0xab;
            m060_begin(&host_exec,&cpu);
            host_exec.block_words=m060_block_limit(cpu.PC,0);
            struct m060_slot *tail=&slots[((pc+8)>>1)%SLOTS];
            assert(m060_dispatch(&host_exec,tail,M68K_GetINSNLength,publish));
            assert(!tail->block && tail->bytes==2);
            execute(tail);
            assert(host_exec.fslw && m060_finish(&host_exec));
            unsigned stack=11*page-64;
            assert(cpu.PC==pc+64 && cpu.D[0].u32==4);
            assert(cpu.A[0].u32==3*page-1 && ram[7*page-1]==0xab);
            assert(be(ram+stack-14)==pc+8 && be(ram+stack-8)==3*page-1);
            assert(be(ram+stack-4)==0x08850080);
            step(); /* RTE */
            assert(cpu.PC==pc+8);
        }
    }
    /* Cross a physical cache line but stop at the ARM page boundary
     * inside an 8 KiB guest page as well as on a 4 KiB guest. */
    unsigned end=page+4096, phys=5*page+4096;
    for(unsigned i=1;i<=10;i++) put_word(phys-2*i,0x5280);
    for(unsigned n=1;n<=10;n++) {
        cpu=saved;
        cpu.PC=end-2*n;
        m060_begin(&host_exec,&cpu);
        host_exec.block_words=m060_block_limit(cpu.PC,0);
        assert(m060_dispatch(&host_exec,s,M68K_GetINSNLength,publish));
        assert(s->bytes==2*(n>8 ? 8 : n));
        if(n>8) {
            assert(s->lines[1]==phys-16);
            struct m060_cache_event event={phys-16,~15u,M060_IC_INVALIDATE};
            m060_evict(&event,s,1);
            assert(!s->bytes);
        }
    }
    s->bytes=0;
    cpu=saved;
    m060_compiling=false;
}

/* Compare each added group with the single-instruction reference,
 * including the architectural condition codes and fall-through PC. */
static void register_prefix(unsigned pc, unsigned code)
{
    struct M68KState saved=cpu;
    unsigned mode=mode_blocks;
    mode_blocks=0;
    const uint16_t ops[]={0x4200,0x4440,0x4680,0x4a40,0x5200,0x5340,
        0x8001,0x9041,0xb001,0xb141,0xc041,0xd001,0xe368,0xe048,
        0x4840,0x4880,0x48c0,0x49c0};
    const uint16_t stop[]={0x4210,0x46c0,0x4ac0,0x50c0,0x80c1,0xe0d0,
                            0x4848,0x48d0,0x4e40,0xf200};
    for (unsigned i=0;i<sizeof stop/sizeof *stop;i++)
        assert(!m060_plain(stop[i],false));
    for (unsigned i=0;i<sizeof ops/sizeof *ops;i++) {
        assert(m060_plain(ops[i],false) && !m060_plain(ops[i],true));
        put_word(code,0x70a5);
        put_word(code+2,ops[i]);
        put_word(code+4,0x4e40);
        cpu=saved;
        cpu.PC=pc;
        cpu.D[1].u32=3;
        step(); step();
        struct M68KState reference=cpu;
        assert(reference.PC==pc+4);
        cpu=saved;
        cpu.PC=pc;
        cpu.D[1].u32=3;
        struct m060_slot *slot=&slots[(pc>>1)%SLOTS];
        slot->bytes=0;
        m060_begin(&host_exec,&cpu);
        host_exec.block_words=m060_block_limit(pc,0);
        m060_compiling=true;
        assert(m060_dispatch(&host_exec,slot,M68K_GetINSNLength,publish));
        assert(slot->block && slot->bytes==4);
        execute(slot);
        assert(m060_finish(&host_exec));
        assert(cpu.PC==reference.PC && cpu.SR==reference.SR &&
               cpu.D[0].u32==reference.D[0].u32 && cpu.D[1].u32==reference.D[1].u32);
        slot->bytes=0;
        m060_compiling=false;
    }
    cpu=saved;
    mode_blocks=mode;
}

/* A SWAP followed by a fresh byte branch. Compare every condition
 * against the host flow reference, including carry and overflow. */
static void branch_tail(unsigned pc,unsigned code)
{
    struct M68KState saved=cpu;
    struct m060_slot *s=&slots[(pc>>1)%SLOTS];
    s->bytes=0;
    put_word(code,0x4840); /* SWAP sets NZ, use all NZVC below as well */
    m060_compiling=true;
    for(unsigned cond=0;cond<16;cond++) {
        for(unsigned flags=0;flags<16;flags++) {
            cpu=saved;
            cpu.PC=pc;
            int displacement=(flags&1) ? -4 : 12;
            unsigned op=0x6000 | cond<<8 | (uint8_t)displacement;
            put_word(code+2,op);
            m060_begin(&host_exec,&cpu);
            host_exec.block_words=m060_block_limit(pc,0);
            assert(m060_dispatch(&host_exec,s,M68K_GetINSNLength,publish));
            assert(host_exec.tail_branch==(cond==1 ? 0 : op));
            execute(s);
            assert(cpu.PC==pc+2);
            cpu.SR=(cpu.SR&~15)|flags;
            uint32_t expected=cond==1 ? pc+2 : pc+4+(condition(cond)?displacement:0);
            assert(m060_finish(&host_exec) && cpu.PC==expected);
        }
    }
    /* The same hot PC must stop at its first instruction if trace,
     * restart handling or the caller's depth limit forbids a pair. */
    put_word(code+2,0x6604);
    for (unsigned i=0;i<4;i++) {
        cpu=saved;
        cpu.PC=pc;
        if (i==0) cpu.SR|=SR_T0;
        if (i==1) cpu.SR|=SR_T1;
        m060_begin(&host_exec,&cpu);
        host_exec.depth=(i==2);
        host_exec.block_words=i==3 ? 1 : m060_block_limit(pc,0);
        assert(m060_dispatch(&host_exec,s,M68K_GetINSNLength,publish));
        assert(!host_exec.tail_branch);
        host_exec.depth=0;
    }
    const unsigned stop[]={0x6600,0x66ff,0x66fd,0x6102,0x4e40};
    for(unsigned i=0;i<sizeof stop/sizeof *stop;i++) {
        cpu=saved;
        cpu.PC=pc;
        put_word(code+2,stop[i]);
        m060_begin(&host_exec,&cpu);
        host_exec.block_words=m060_block_limit(pc,0);
        assert(m060_dispatch(&host_exec,s,M68K_GetINSNLength,publish));
        assert(!host_exec.tail_branch);
    }
    s->bytes=0;
    cpu=saved;
    m060_compiling=false;
}

/* Compare a faultable head and a dependent suffix with two independent
 * checkpoints. Repeat selection with a changed mapping at the same PC. */
static void memory_prefix(unsigned pc,unsigned code,unsigned p)
{
    struct M68KState saved=cpu;
    struct m060_exec *e=&host_exec;
    struct m060_slot *s=&slots[(pc>>1)%SLOTS];
    unsigned mode=mode_blocks, va=2*p+128, data=6*p+128, pa;
    mode_blocks=0;
    const uint16_t ops[]={0x1010,0x3018,0x2020,0x2250,0x2218,
        0x1080,0x30c0,0x2100,0x20c0,0x4a90,0x8090,0x9090,0xb090,0xc090,0xd090};
    put_word(code+2,0x5280);
    put_word(code+4,0x2010); /* second memory operation must stay separate */
    for(unsigned i=0;i<sizeof ops/sizeof *ops;i++) {
        put_word(code,ops[i]);
        cpu=saved;
        cpu.PC=pc;
        cpu.D[0].u32=0xa5ab1234;
        cpu.A[0].u32=va;
        struct M68KState start=cpu;
        memset(ram+data-4,0x57,8);
        step(); step();
        struct M68KState ref=cpu;
        uint8_t expected[8];
        memcpy(expected,ram+data-4,8);
        memset(ram+data-4,0x57,8);
        cpu=start;
        m060_begin(e,&cpu);
        assert(!m060_translate(&e->mmu,va,true,false,true,&pa) && pa==data);
        e->block_words=8;
        m060_compiling=true;
        assert(m060_dispatch(e,s,M68K_GetINSNLength,publish));
        assert(s->block && s->bytes==4);
        execute(s);
        assert(m060_finish(e));
        assert(cpu.PC==pc+4 && cpu.PC==ref.PC && cpu.SR==ref.SR &&
               !__builtin_memcmp(cpu.A,ref.A,sizeof cpu.A) && !__builtin_memcmp(cpu.D,ref.D,sizeof cpu.D));
        assert(!__builtin_memcmp(expected,ram+data-4,8));
        m060_compiling=false;
    }
    put_word(code,0x20c0); /* MOVE.L D0,(A0)+ */
    for(unsigned i=0;i<4;i++) {
        cpu=saved;
        cpu.PC=pc;
        cpu.A[0].u32=i==1 ? pc-0x02000000+2 : i==2 ? 3*p-1 : va;
        cpu.D[0].u32=77;
        m060_begin(e,&cpu);
        assert(!m060_translate(&e->mmu,cpu.A[0].u32,true,false,true,&pa));
        e->block_words=8;
        m060_compiling=true;
        assert(m060_dispatch(e,s,M68K_GetINSNLength,publish));
        assert(s->block==(i==0 || i==3));
        if(i==3) {
            descriptor_write(NULL,0x808,6*p+5);
            m060_flush(&e->mmu,true,true,0,false);
            memset(ram+data,0xac,4);
            execute(s);
            assert(e->fslw && m060_finish(e));
            assert(cpu.PC==p+320 && cpu.A[0].u32==va && cpu.D[0].u32==77);
            assert(be(ram+data)==0xacacacac && be(ram+11*p-78)==pc);
            assert(be(ram+11*p-72)==va);
            descriptor_write(NULL,0x808,6*p+1);
            m060_flush(&e->mmu,true,true,0,false);
            m060_compiling=false;
            step(); /* RTE */
            assert(cpu.PC==pc);
            step(); step();
            assert(cpu.PC==pc+4 && cpu.A[0].u32==va+4 && cpu.D[0].u32==78);
            assert(be(ram+data)==77);
        }
        m060_compiling=false;
    }
    /* A low logical PC triggers the MOVE emitter's store barrier even
     * when both operands are normal mapped memory. */
    cpu=saved;
    cpu.PC=pc-0x02000000;
    cpu.A[0].u32=va;
    m060_begin(e,&cpu);
    assert(!m060_translate(&e->mmu,va,true,false,true,&pa));
    e->block_words=8;
    m060_compiling=true;
    assert(m060_dispatch(e,s,M68K_GetINSNLength,publish));
    assert(!s->block && s->bytes==2);
    m060_compiling=false;
    s->bytes=0;
    mode_blocks=mode;
    cpu=saved;
}

/* Bare 060 fixture with separate logical and physical addresses. Execute
 * a linked prefix, change its target, then take IRQ and fault exits. */
/* Independent decode and truth table for operations retiring without
 * the ordinary per-instruction checkpoint. */
static void resident_decode(void)
{
    for (unsigned op=0;op<65536;op++) {
        unsigned mode=(op>>3)&7;
        assert(m060_direct_load(op)==((op>>12)==2 && ((op>>6)&7)==0 &&
                                      (mode==2 || mode==3)));
        assert(m060_short_branch(op)==((op>>12)==6 && ((op>>8)&15)!=1 &&
                                       (int8_t)op!=0 && !(op&1)));
    }
    /* Construct legal one-memory MOVE encodings independently, including
     * the reversed destination fields. Exclude same-An auto-updates. */
    static bool move[65536];
    for (unsigned line=1;line<=3;line++)
    for (unsigned reg=0;reg<(line==1 ? 8 : 16);reg++)
    for (unsigned ea=16;ea<48;ea++) {
        if ((ea>=24 && ea<40) && reg==8+(ea&7)) continue;
        unsigned dst=((reg&7)<<9)|((reg&8)<<3);
        unsigned mem=((ea&7)<<9)|((ea&56)<<3);
        move[(line<<12)|dst|ea]=true;
        move[(line<<12)|mem|reg]=true;
    }
    for (unsigned op=0;op<65536;op++) assert(move[op]==m060_memory_move(op));
    for (unsigned live=0;live<16;live++) {
        bool n=live&8, z=live&4, c=live&2, v=live&1;
        bool taken[]={true,false,!c&&!z,c||z,!c,c,!z,z,!v,v,!n,n,
                      n==v,n!=v,!z&&n==v,z||n!=v};
        unsigned sr=m060_guest_sr(live|0x2010);
        assert((sr&~15u)==0x2010);
        for (unsigned cc=0;cc<16;cc++)
            assert(m060_branch_taken(cc,sr)==taken[cc]);
    }
}

static void block_tests(unsigned p)
{
    resident_decode();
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
    descriptor_write(NULL,0x204,0x602); /* Fast RAM alias for store blocks */
    memory_prefix(0x02000000+pc+192,code+192,p);
    branch_tail(pc+160,code+160);
    register_prefix(pc+128,code+128);
    kernel_prefix(pc,code,p);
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
