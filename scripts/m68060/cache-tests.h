/* SPDX-License-Identifier: MPL-2.0 */
extern block cache_line, cache_page, cache_all, cache_reserved, cache_write, cache_read;
extern block generated_one, generated_two;

static int cache_length(uint16_t *pc)
{
    return test_exec.op==0x4e7a || test_exec.op==0x4e7b ? 2 : M68K_GetLineFLength(pc);
}

static void cache_matrix(unsigned p)
{
    struct M68KState saved=cpu;
    struct m060_exec *e=&test_exec;
    struct m060_slot scratch={0};
    /* The identity JIT must leave PC on the serialized instruction.
     * The following MOVEQ must not be executed. */
    block *entries[]={cache_line,cache_page,cache_all,cache_reserved,cache_write,cache_read};
    for (unsigned i=0;i<6;i++) {
        struct result r={.start_pc=0x4000,.sr=SR_S,.d0=0xbad};
        cpu.DispatchRequest=0;
        execute(&cpu,entries[i],&r);
        assert(cpu.DispatchRequest==1 && r.pc==0x4000 && r.d0==0xbad && !r.vector);
    }
    cpu.DispatchRequest=0;
    /* Exercise every selector, scope, privilege, register and DPI
     * combination with an unaligned physical address outside guest RAM. */
    for (unsigned user=0;user<2;user++)
    for (unsigned dpi=0;dpi<2;dpi++)
    for (unsigned i=0;i<256;i++) {
        unsigned scope=(i>>3)&3, caches=i>>6;
        cpu.SR=(user ? 0 : SR_S)|31;
        cpu.PC=p+32;
        cpu.CACR=dpi<<28;
        unsigned address=cpu.A[i%8].u32=0xf1235ff7+i*4096;
        desc_write(0,5*p+32,(0xf400u+i)<<16);
        m060_begin(e,&cpu);
        assert(!m060_dispatch(e,&scratch,cache_length,test_publish) && !e->fslw);
        unsigned exception=!scope ? 16 : user ? 32 : 0;
        assert(e->exception==exception && cpu.PC==p+32+(exception?0:2));
        assert(cpu.SR==((user?0:SR_S)|31) && cpu.A[i%8].u32==address);
        if (exception) { assert(!e->cache.actions); continue; }
        unsigned mask=scope==1 ? 0xfffffff0u : scope==2 ? ~(p-1) : 0;
        assert(e->cache.mask==mask && e->cache.base==(address&mask));
        unsigned flags=(caches&2) ? M060_IC_INVALIDATE : 0;
        if (caches&1) {
            if (i&32) flags|=M060_DC_PUSH;
            if (!(i&32) || !dpi) flags|=M060_DC_INVALIDATE;
        }
        assert(e->cache.actions==flags);
    }
    cpu=saved;
    for (unsigned n=0;n<16;n++)
    for (unsigned bit=0;bit<=32;bit++) {
        uint32_t value=bit==32 ? UINT32_MAX : 1u<<bit;
        uint32_t *reg=n<8 ? &cpu.D[n].u32 : &cpu.A[n-8].u32;
        cpu.SR=SR_S|31;
        cpu.PC=p+32;
        cpu.CACR=0;
        *reg=value;
        desc_write(0,5*p+32,0x4e7b0002|(n<<12));
        m060_begin(e,&cpu);
        assert(!m060_dispatch(e,&scratch,cache_length,test_publish));
        assert(!e->exception && cpu.PC==p+36 && cpu.CACR==(value&0xf880e000));
        assert(!!e->cache.actions==!!(value&0xe000));
        desc_write(0,5*p+36,0x4e7a0002|(n<<12));
        *reg=0;
        m060_begin(e,&cpu);
        assert(!m060_dispatch(e,&scratch,cache_length,test_publish));
        assert(*reg==cpu.CACR && cpu.PC==p+40 && !e->exception);
        if (n==15) assert(cpu.ISP.u32==*reg && cpu.MSP.u32==*reg);
        cpu.SR=0;
        cpu.PC=p+32;
        *reg=~value;
        m060_begin(e,&cpu);
        assert(!m060_dispatch(e,&scratch,cache_length,test_publish));
        assert(e->exception==32 && cpu.CACR==(value&0xf880e000) && cpu.PC==p+32);
    }
    cpu=saved;
}

static int generated_length(uint16_t *pc)
{
    return test_exec.op>>12==7 ? 1 : M68K_GetMoveLength(pc);
}

/* Darwin runs signed, preassembled blocks for the two generated words.
 * The kernel and this runner share fetch, slot selection and revalidation. */
static block *published_code;
static bool publish_generated(struct m060_slot *slot, uint32_t pc)
{
    assert(test_exec.op==0x7001 || test_exec.op==0x7002);
    published_code=test_exec.op==0x7001 ? generated_one : generated_two;
    return test_publish(slot,pc);
}

static void code_aliases(unsigned p)
{
    struct M68KState saved=cpu;
    struct m060_exec *e=&test_exec;
    struct m060_slot slot[3]={0};
    cpu.SR=SR_S;
    cpu.PC=p+64;
    publications=0;
    for (unsigned i=0;i<4096;i++) {
        /* Same VA, two physical pages. Occasionally change only the
         * mapping, only the bytes, or neither. Write via a data alias. */
        unsigned page=5+((i>>1)&1);
        unsigned value=1+((i/3)&1);
        desc_write(0,0x804,page*p+1);
        desc_write(0,0x808,page*p+1);
        m060_flush(&e->mmu,true,true,0,false);
        uint8_t bytes[]={0x70,value};
        m060_begin(e,&cpu);
        assert(m060_operand(e,2*p+64,bytes,2,M060_WRITE) && m060_finish(e));
        m060_begin(e,&cpu);
        assert(m060_dispatch(e,slot,generated_length,publish_generated));
        assert(slot->lines[0]==page*p+64);
        struct result r={.start_pc=cpu.PC};
        execute(&cpu,published_code,&r);
        assert(r.d0==value && r.pc==cpu.PC+2 && publications==1+i/3);
    }
    /* A six-byte immediate spanning noncontiguous physical pages.
     * A hit on the SECOND line must invalidate the entire translation. */
    desc_write(0,0x804,5*p+1);
    desc_write(0,0x808,9*p+1);
    m060_flush(&e->mmu,true,true,0,false);
    cpu.PC=2*p-2;
    desc_write(0,6*p-2,0x203c0000);
    desc_write(0,9*p,0x11223344);
    m060_begin(e,&cpu);
    assert(m060_dispatch(e,slot+1,generated_length,test_publish));
    assert(slot[1].bytes==6 && slot[1].lines[0]==6*p-16 && slot[1].lines[1]==9*p);
    slot[2]=slot[1];
    slot[2].lines[1]+=16;
    cpu.A[0].u32=9*p+3;
    m060_begin(e,&cpu);
    assert(m060_control(e,0xf448)); /* CINVL DC */
    m060_evict(&e->cache,slot,3);
    assert(slot[1].bytes==6);
    m060_begin(e,&cpu);
    assert(m060_control(e,0xf488)); /* CINVL IC */
    m060_evict(&e->cache,slot,3);
    assert(!slot[1].bytes && slot[2].bytes==6 && slot[0].bytes==2);
    m060_begin(e,&cpu);
    assert(m060_control(e,0xf4f0)); /* CPUSHP BC */
    m060_evict(&e->cache,slot,3);
    assert(!slot[2].bytes && slot[0].bytes==2);
    m060_begin(e,&cpu);
    assert(m060_control(e,0xf498)); /* CINVA IC */
    m060_evict(&e->cache,slot,3);
    assert(!slot[0].bytes);
    desc_write(0,0x808,9*p+5);
    m060_flush(&e->mmu,true,true,0,false);
    cpu=saved;
}
