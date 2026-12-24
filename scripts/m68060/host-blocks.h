/* SPDX-License-Identifier: MPL-2.0
 * Bounded, register-only regions. Validate both sides of a direct native
 * link as a single cache entry. No branch can escape its allocation. */
static struct m060_slot regions[SLOTS];
static unsigned region_runs, links, rebuilt, sentinel;
static bool plain(unsigned op)
{
    if ((op&0xf100)==0x7000) return true; /* MOVEQ */
    if ((op&0xf0f8)==0x5080) return true; /* ADDQ/SUBQ.L Dn */
    switch (op&0xf1f8) {
    case 0x2000: case 0x8080: case 0x9080: case 0xb080:
    case 0xb180: case 0xc080: case 0xd080: return true;
    default: return false;
    }
}

static void compile_region(struct m060_slot *s,unsigned index,unsigned count)
{
    struct m060_exec *e=&host_exec;
    if (s->bytes && s->pc==e->pc) ++rebuilt;
    ++profile.regions;
    s->pc=e->pc;
    s->bytes=count*2;
    __builtin_memcpy(s->image,e->image,s->bytes);
    s->code=dest=jit+(SLOTS+index)*WORDS;
    /* Independently flush allocator, flags and PC at each link. */
    coalesce=1;
    unsigned first=count>=4 ? count/2 : count;
    link_words=first<count ? WORDS/2 : 0;
    /* Leave manually assembled exception fixtures on their explicit branch. */
    emitting=link_mode;
    block("mmu_region",NULL,first);
    emitting=DIRECT;
    if (first<count) {
        link_words=0;
        dest+=WORDS/2;
        e->pc+=2*first;
        __builtin_memset(e->image,0,sizeof e->image);
        __builtin_memcpy(e->image,s->image+2*first,2*(count-first));
        block("mmu_region",NULL,count-first);
        e->pc=s->pc;
        __builtin_memcpy(e->image,s->image,s->bytes);
    }
    coalesce=0;
}

/* Reference execution uses the normal checked fetch and memory gateway.
 * The whitelist excludes memory, branches, privileged and trapping ops. */
static void compare_region(unsigned count)
{
    struct M68KState actual=cpu;
    struct m060_exec *e=&host_exec;
    __builtin_memcpy(&cpu,e->before,M060_ARCH_BYTES);
    for (unsigned i=0;i<count;i++) {
        struct m060_slot *s=&slots[(cpu.PC>>1)%SLOTS];
        m060_begin(e,&cpu);
        if(!m060_dispatch(e,s,M68K_GetINSNLength,publish) || !s->code)
            stop("reference dispatch");
        execute(s);
        if(e->exception || e->fslw || !m060_finish(e)) stop("reference fault");
    }
    if(__builtin_memcmp(&cpu,&actual,M060_ARCH_BYTES)) stop("block state mismatch");
}

static void run_pair(struct m060_slot *s,unsigned count)
{
    uint32_t target=s->pc+2*(count/2);
    uintptr_t adapter=(uintptr_t)(s->code+WORDS/2-1);
    const char *result="direct";
    uint64_t *hit=NULL;
    ++profile.attempts;
    if(link_mode==CHAIN) {
        unsigned frame=aga_frame_count(aga);
        if(frame!=host_epoch) {
            chain_clear(&host_links);
            host_epoch=frame;
        }
        /* The same guest PC can be a suffix of different regions. A
         * cached pointer is usable only for this exact validated pair. */
        struct ChainSet *a=chain_slot(&host_links,target);
        struct ChainSet *b=chain_alternate(&host_links,target);
        struct ChainTarget *o=chain_spill(&host_links,target);
        uintptr_t entry=0;
        if(a->first.pc==target) {entry=a->first.entry; hit=&profile.primary; result="primary";}
        else if(b->second_pc==target) {entry=b->second_entry; hit=&profile.secondary; result="secondary";}
        else if(o->pc==target) {entry=o->entry; hit=&profile.overflow; result="overflow";}
        if(entry && entry!=adapter) {
            chain_drop(&host_links,target);
            ++profile.conflicts;
            hit=NULL;
        }
        chain_begin(&cpu,&host_links,&host_epoch,frame,cpu.SR);
    }
    execute(s);
    if (link_mode!=DIRECT) {
        if (cpu.PC==target) {
            result="dispatch";
            if(link_mode==CHAIN) {
                result=hit ? "blocked" : "miss";
                if(hit) ++profile.blocked;
                else ++profile.misses;
                if(cpu.Chain) chain_publish(&host_links,target,adapter);
            }
            struct m060_slot next={.code=s->code+WORDS/2};
            execute(&next);
        } else {
            if (!hit || !cpu.Chain || host_links.remaining!=CHAIN_HOPS-1)
                stop("unexpected chain target");
            ++*hit;
        }
        cpu.Chain=NULL;
    }
    if (edge_trace && trace_left) {
        --trace_left;
        fprintf(edge_trace,"%u,%" PRIu64 ",%08x,%08x,%s\n",aga_frame_count(aga),cycles,s->pc,target,result);
    }
}

static bool region(unsigned budget)
{
    struct m060_exec *e=&host_exec;
    if (budget<2 || e->trace || e->depth || e->fetched!=2 || !plain(e->op)) return false;
    /* The first instruction has already been translated. Never look into
     * a second page or perform speculative chipset or reporting reads. */
    unsigned pa=e->lines[0]+(e->pc&15);
    unsigned limit=(4096-(pa&4095))/2;
    if (limit>budget) limit=budget;
    if (limit>M060_WINDOW/2) limit=M060_WINDOW/2;
    if (!descriptor_ram(pa&~3u) && !(pa>=ROM && pa<0x1000000)) return false;
    if (limit<2 || !transfer(NULL,pa+2,e->image+2,2*limit-2,false)) return false;
    unsigned count=1;
    while(count<limit && e->pc+2*count!=sentinel &&
          plain(m060_window(e,e->pc+2*count,2))) ++count;
    if(count<2) return false;
    unsigned index=(e->pc>>1)%SLOTS;
    struct m060_slot *s=&regions[index];
    if(s->pc!=e->pc || s->bytes!=2*count || __builtin_memcmp(s->image,e->image,2*count))
        compile_region(s,index,count);
    else ++profile.region_hits;
    for(unsigned i=0;i<((e->pc&15)+s->bytes+15)/16;i++) s->lines[i]=(pa&~15u)+16*i;
    unsigned pc=e->pc;
    if (count>=4) run_pair(s,count);
    else execute(s);
    if(cpu.PC!=pc+count*2 || e->exception || e->fslw || !m060_finish(e)) stop("block exit");
    if(mode_blocks==2) compare_region(count);
    region_runs++;
    links+=count>=4;
    cycles+=count-1;
    for(unsigned i=1;i<count;i++) history[past++%32]=pc+2*i;
    return true;
}

static void block_stats(void)
{
    fprintf(stderr,"regions=%u links=%u rebuilt=%u\n",region_runs,links,rebuilt);
}
