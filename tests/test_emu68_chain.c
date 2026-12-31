/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "support.h"
#include "M68k.h"
#include "config.h"
#include "jit_chain.h"

enum { MODES = 20, SAMPLES = 9, BLOCKS = 1800000 };

static unsigned pc(unsigned i) { return 4096 + 16*(i%8); }
static unsigned conflicts(unsigned mode)
{
    static const unsigned sizes[] = {0, 2, 0, 3, 4, 8, 8, 8, 8, 8, 8};
    return sizes[mode/2];
}

static unsigned address_of(unsigned mode, unsigned i)
{
    unsigned count = conflicts(mode);
    /* These eight PCs share both indices even with the full-width fold. */
    static const unsigned aliases[] = {
        0x1000, 0xeefe, 0x11302, 0x1edfc, 0x21706, 0x2e9f8, 0x31404, 0x3eafa
    };
    /* First constrain the low four halfword bits, then the folded index. */
    static const unsigned aligned[] = {
        0x1000, 0x8f1e0, 0x10d1c0, 0x183020, 0x209180, 0x287060, 0x305040, 0x38b1a0
    };
    static const unsigned triple[] = {
        0x1000, 0xcfeee, 0x152332, 0x19cddc, 0x269988, 0x2a7766, 0x33aaba, 0x3f4454
    };
    if (mode/2==9) return triple[i%8];
    if (mode/2==8) return aligned[i%8];
    if (mode/2==7) return aliases[i%8];
    /* These shared both indices in the initial 8/9-bit fold prototype. */
    if (mode/2==6) return 4096 + 256*(i%2) + 131072*((i%8)/2);
    /* 0x202 changes the same bits in each byte, cancelling in the fold. */
    return count ? 4096 + 514*(i%count) : pc(i);
}

#ifdef GENERATE
void kprintf(const char *fmt, ...) { abort(); }
int main(void)
{
    uint32_t code[128];
    struct TranslatorContext ctx = {.tc_CodePtr=code,.tc_CodeEnd=code+128};
#ifdef CM5_FP_LINK
    /* An ordinary exit should exhaust the same budget in eight hops. */
    puts(".text\n.p2align 8\n.globl _ordinary\n_ordinary:\nmov w9,#4096\nadd w6,w6,#1");
    emit_chain(&ctx,9);
    for (uint32_t *p=code;p<ctx.tc_CodePtr;p++) printf(".long 0x%x\n",*p);
    /* Seed and read NZCV outside the timed walk. No instructions in
     * the synthetic blocks or the walk adapter should change flags. */
    puts(".globl _walk_flags\n_walk_flags:\n"
         "stp x5,x30,[sp,#-16]!\nldr w6,[x5]\nmsr nzcv,x6\nbl _walk\n"
         "mrs x6,nzcv\nldp x5,x30,[sp],#16\nstr w6,[x5]\nret");
    ctx.tc_CodePtr=code;
    ctx.tc_FPBatch.compare_end=code+2;
    ctx.tc_FPBatch.expr.end=code+3;
#endif
    /* Darwin reserves x18, so use w9 for the guest PC. */
    emit_chain(&ctx, 9);
    /* Each synthetic block occupies exactly 256 bytes. */
    assert(ctx.tc_CodePtr-code+18<=64);
    puts(".text\n.globl _walk\n_walk:\n"
         "mov v20.d[1],x0\nmov x12,x2\nmov x8,x4\nmov w6,#0\nmov w10,#0\nstr x30,[sp,#-16]!\n"
         "mov v19.s[3],w3\nblr x1\nmov w0,w9\norr x0,x0,x6,lsl #32\n"
         "mov w1,v19.s[3]\nstr w1,[x8]\nstr w10,[x8,#4]\nstr x12,[x8,#8]\nldr x30,[sp],#16\nret");
    puts(".globl _probe\n_probe:\nmov w9,w3");
    for (uint32_t *p=code;p<ctx.tc_CodePtr;p++) printf(".long 0x%x\n",*p);
    for (int mode=0;mode<MODES;mode++) {
        printf(".p2align 8\n.globl _ring%d\n_ring%d:\n",mode,mode);
        for (int i=0;i<8;i++) {
            printf("mov w9,#%d\nadd w6,w6,#1\n",address_of(mode, i+1)&65535);
            if (mode>=12) printf("movk w9,#%u,lsl #16\n",address_of(mode,i+1)>>16);
            if (mode/2==2)
                for (int j=0;j<16;j++) puts("add w10,w10,#1");
            if (mode&1) {
                for (uint32_t *p=code;p<ctx.tc_CodePtr;p++) printf(".long 0x%x\n",*p);
            } else puts("ret");
            puts(".p2align 8");
        }
    }
}
#else
#include "lru.inc"
struct Result { uint32_t last, work; uintptr_t entry; };
extern uint8_t probe[], ring0[], ring1[], ring2[], ring3[], ring4[], ring5[];
extern uint8_t ring6[], ring7[], ring8[], ring9[], ring10[], ring11[];
extern uint8_t ring12[], ring13[], ring14[], ring15[];
extern uint8_t ring16[], ring17[], ring18[], ring19[];
extern uint64_t walk(struct M68KState *, void *, uintptr_t, uint32_t,
                     struct Result *);
static struct ChainCache cache;
static struct M68KState cpu;
static volatile uint32_t frame;
static uint8_t *block(unsigned mode,unsigned i)
{
    static uint8_t *const rings[]={ring0,ring1,ring2,ring3,ring4,ring5,
                                   ring6,ring7,ring8,ring9,ring10,ring11,
                                   ring12,ring13,ring14,ring15,
                                   ring16,ring17,ring18,ring19};
    return rings[mode]+256*(i%8);
}

static void setup(int mode)
{
    chain_clear(&cache);
    chain_begin(&cpu,&cache,&frame,frame,0);
    if (!(mode&1)) cpu.Chain=NULL;
    __builtin_memset(LRU_cache,0,sizeof LRU_cache);
    __builtin_memset(LRU_alloc,0xff,sizeof LRU_alloc);
    unsigned count=conflicts(mode);
    for (unsigned i=0;i<(count?count:8);i++) {
        unsigned addr=address_of(mode,i);
        uintptr_t entry=(uintptr_t)block(mode,i);
        if (count) assert(chain_slot(&cache,addr)==chain_slot(&cache,pc(0)));
        struct Entry *set=&LRU_cache[ADDR_2_SET(addr)*EMU68_LRU_WAY_COUNT];
        unsigned way=0;
        while (way<EMU68_LRU_WAY_COUNT && set[way].arm) ++way;
        assert(way<EMU68_LRU_WAY_COUNT);
        set[way]=(struct Entry){addr,(void*)entry};
        if(mode&1) chain_publish(&cache,addr,entry);
    }
}

static void check(unsigned hops, int stop)
{
    struct Result r;
    uintptr_t entry=stop?0:(uintptr_t)ring1;
    uint64_t v=walk(&cpu,ring1,entry,pc(0),&r);
    assert(v>>32==hops+1 && (uint32_t)v==pc(hops+1));
    assert(r.last==pc(hops) && r.entry==(stop?0:(uintptr_t)block(1,hops)));
}

/* The probe enters the actual emitted lookup using the supplied guest PC.
 * A hit runs exactly one unchained target, a miss returns immediately. */
static void expect_target(uint32_t addr, uintptr_t expected)
{
    struct Result r;
    cache.remaining=1;
    uint64_t result=walk(&cpu,probe,(uintptr_t)probe,addr,&r);
    assert(result>>32==(expected!=0));
    assert(r.entry==(expected ? expected : (uintptr_t)probe));
    assert(r.last==addr);
}

static void check_all_sets(void)
{
    uintptr_t x=(uintptr_t)block(0,0), y=(uintptr_t)block(0,1);
    chain_begin(&cpu,&cache,&frame,frame,0);
    chain_clear(&cache);
    for (unsigned i=0;i<CHAIN_SETS;i++) {
        uint32_t a=0x80000000u+2*i, b=a^0x100u;
        assert(chain_slot(&cache,a)==&cache.set[i]);
        assert(chain_slot(&cache,b)==&cache.set[i]);
        chain_publish(&cache,a,x);
        chain_publish(&cache,b,y);
    }
    for (unsigned i=0;i<CHAIN_SETS;i++) {
        uint32_t a=0x80000000u+2*i, b=a^0x100u;
        expect_target(a,x);
        expect_target(b,y);
        expect_target(a^0x10000u,0);
        uint32_t dead=(i&1) ? a : b;
        chain_drop(&cache,dead);
        expect_target(dead,0);
        expect_target(dead==a ? b : a,dead==a ? y : x);
    }
    chain_clear(&cache);
    chain_publish(&cache,0,x);
    chain_publish(&cache,1,y);
    chain_publish(&cache,2,0);
    for (unsigned i=0;i<3;i++) expect_target(i,0);
    for (unsigned i=0;i<CHAIN_SETS;i++)
        expect_target(0x80000000u+2*i+((i&1)?256:0),0);
}

static void check_replacement(void)
{
    uintptr_t x=(uintptr_t)block(0,0), y=(uintptr_t)block(0,1);
    for (unsigned mode=11;mode<=17;mode+=2) {
        setup(mode);
        for (unsigned i=0;i<8;i++)
            expect_target(address_of(mode,i),(uintptr_t)block(mode,i));
        /* Remove the primary, then refresh a secondary with the same
         * primary index. Dropping it must leave no stale duplicate. */
        chain_drop(&cache,address_of(mode,0));
        chain_publish(&cache,address_of(mode,1),y);
        expect_target(address_of(mode,1),y);
        chain_drop(&cache,address_of(mode,1));
        expect_target(address_of(mode,1),0);
        for (unsigned i=2;i<8;i++)
            expect_target(address_of(mode,i),(uintptr_t)block(mode,i));
    }

    unsigned a=address_of(19,0), b=address_of(19,1), c=address_of(19,2);
    unsigned d=address_of(19,3);
    chain_clear(&cache);
    for (unsigned i=0;i<8;i++) {
        unsigned addr=address_of(19,i);
        assert(chain_alternate(&cache,addr)==chain_alternate(&cache,a));
        assert(chain_spill(&cache,addr)==chain_spill(&cache,a));
    }
    chain_publish(&cache,a,x);
    chain_publish(&cache,b,y);
    chain_publish(&cache,c,x);
    assert(chain_spill(&cache,c)->pc==c);
    chain_publish(&cache,d,y);
    expect_target(a,x);
    expect_target(b,y);
    expect_target(c,0);
    expect_target(d,y);
    for (unsigned i=0;i<CHAIN_HOLD;i++) {
        chain_publish(&cache,c,x);
        expect_target(c,0);
    }
    chain_publish(&cache,c,x);
    expect_target(a,x);
    expect_target(b,0);
    expect_target(c,x);
    expect_target(d,y);
    chain_drop(&cache,a);
    assert(!chain_slot(&cache,a)->hold);
    expect_target(a,0);
    expect_target(c,x);
}

static void check_overflow(void)
{
    uintptr_t x=(uintptr_t)block(0,0), y=(uintptr_t)block(0,1);
    /* A common XOR preserves the collisions while varying the spill slot. */
    for (unsigned i=0;i<CHAIN_SPILL_COUNT;i++) {
        uint32_t c=address_of(15,2);
        unsigned adjust=2*(i ^ (unsigned)(chain_spill(&cache,c)-cache.overflow));
        uint32_t a=address_of(15,0)^adjust, b=address_of(15,1)^adjust;
        c^=adjust;
        chain_clear(&cache);
        chain_publish(&cache,a,y);
        chain_publish(&cache,b,y);
        chain_publish(&cache,c,x);
        assert(cache.overflow[i].pc==c);
        cpu.INT64=1;
        expect_target(c,0);
        cpu.INT64=0;
        frame++;
        expect_target(c,0);
        chain_begin(&cpu,&cache,&frame,frame,0);
        expect_target(c,x);
        chain_drop(&cache,b);
        chain_drop(&cache,a);
        chain_publish(&cache,c,y);
        expect_target(c,y);
        assert(!chain_slot(&cache,c)->first.entry);
        assert(!chain_alternate(&cache,c)->second_entry);
        chain_drop(&cache,c);
        expect_target(c,0);
        chain_publish(&cache,a,x);
        chain_publish(&cache,b,x);
        chain_publish(&cache,c,y);
        chain_clear(&cache);
        expect_target(c,0);
    }
    /* Fill every overflow slot at once, then drop alternating entries. */
    for (unsigned i=0;i<CHAIN_SPILL_COUNT;i++)
        for (unsigned j=0;j<3;j++)
            chain_publish(&cache,address_of(15,j)^(2*i),j==2 ? y : x);
    for (unsigned i=0;i<CHAIN_SPILL_COUNT;i++) {
        unsigned c=address_of(15,2)^(2*i);
        assert(chain_spill(&cache,c)->pc==c);
        if (i&1) chain_drop(&cache,c);
    }
    for (unsigned i=0;i<CHAIN_SPILL_COUNT;i++)
        expect_target(address_of(15,2)^(2*i),(i&1) ? 0 : y);
}

static void check_relocation(void)
{
    /* 0x1000 and 0x1202 share a primary. Their secondary indices
     * match 0x20 and 0x26 respectively. The ^256 partners occupy
     * the latter PCs' primary slots, forcing secondary placements. */
    uintptr_t x=(uintptr_t)block(0,0), y=(uintptr_t)block(0,1);
    for (unsigned path=0;path<2;path++) {
        chain_clear(&cache);
        chain_publish(&cache,0x1000,x);
        chain_publish(&cache,0x126,y);
        chain_publish(&cache,0x26,x);
        if (path) {
            chain_publish(&cache,0x120,x);
            chain_publish(&cache,0x20,y);
            chain_drop(&cache,0x126);
        }
        chain_publish(&cache,0x1202,y);
        expect_target(0x1000,x);
        expect_target(0x1202,y);
        expect_target(0x26,x);
        if (path) {
            assert(chain_slot(&cache,0x26)->first.pc==0x26);
            expect_target(0x120,x);
            expect_target(0x20,y);
        } else {
            assert(chain_alternate(&cache,0x1000)->second_pc==0x1000);
            expect_target(0x126,y);
        }
        chain_drop(&cache,0x1000);
        chain_drop(&cache,0x26);
        expect_target(0x1000,0);
        expect_target(0x26,0);
        expect_target(0x1202,y);
    }
}

/* Mix refreshes, drops, flushes and relocations. A valid target can be
 * evicted at any time, but every retained pointer must still be current. */
static void check_churn(void)
{
    enum { N = 512 };
    uint32_t addr[N], seed=0x6804005;
    uintptr_t current[N]={0};
    chain_clear(&cache);
    for (unsigned i=0;i<N;i++)
        addr[i]=0x80000000u + i*0x40102u;
    for (unsigned step=0;step<32768;step++) {
        seed=seed*1664525u+1013904223u;
        unsigned i=(seed>>12)%N;
        if (!(step%4096)) {
            chain_clear(&cache);
            __builtin_memset(current,0,sizeof current);
        } else if ((seed>>30)==0) {
            chain_drop(&cache,addr[i]);
            current[i]=0;
        } else {
            current[i]=(uintptr_t)block(0,seed>>24);
            chain_publish(&cache,addr[i],current[i]);
        }
        if (step%256!=255) continue;
        for (unsigned j=0;j<N;j++) {
            struct ChainSet *a=chain_slot(&cache,addr[j]);
            struct ChainSet *b=chain_alternate(&cache,addr[j]);
            int first=a->first.pc==addr[j], second=b->second_pc==addr[j];
            int third=chain_spill(&cache,addr[j])->pc==addr[j];
            assert(first+second+third<=1);
            if (first || second || third) assert(current[j]);
            expect_target(addr[j],(first || second || third) ? current[j] : 0);
        }
        for (unsigned j=0;j<CHAIN_SPILL_COUNT;j++) {
            struct ChainTarget *t=&cache.overflow[j];
            if (t->entry) assert(chain_spill(&cache,t->pc)==t);
        }
        for (unsigned j=0;j<CHAIN_SETS;j++) {
            struct ChainSet *s=&cache.set[j];
            if (s->first.entry) assert(chain_slot(&cache,s->first.pc)==s);
            if (s->second_entry) assert(chain_alternate(&cache,s->second_pc)==s);
        }
    }
}

static double bench(int mode, unsigned *dispatches)
{
    setup(mode);
    unsigned calls=0, work=0;
    uint32_t address=pc(0);
    unsigned done=0;
    uint64_t t=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    while (done<BLOCKS) {
        assert(!cpu.INT64 && !cpu.THROTTLE && frame==cache.seen);
        void *entry=LRU_FindBlock(address);
        assert(entry);
        if(mode&1) {
            chain_begin(&cpu,&cache,&frame,cache.seen,0);
            chain_publish(&cache,address,(uintptr_t)entry);
        }
        struct Result r;
        uint64_t v=walk(&cpu,entry,(uintptr_t)entry,address,&r);
        work+=r.work;
        calls++;
        done+=v>>32;
        address=v;
    }
    uint64_t elapsed=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-t;
    assert(address==address_of(mode,done) && done>=BLOCKS && done<=BLOCKS+CHAIN_HOPS);
    assert(work==(mode/2==2 ? done*16 : 0));
    if (!(mode&1)) assert(calls==done);
    else if (mode<18) assert(calls*(1+CHAIN_HOPS)==done);
    else assert(calls<done && calls>done/(1+CHAIN_HOPS));
    *dispatches=calls;
    return (double)elapsed/done;
}
static int cmp(const void *a,const void *b)
{
    double x=*(const double*)a,y=*(const double*)b;
    return (x>y)-(x<y);
}
int main(void)
{
#ifdef CM5_FP_LINK
    extern uint8_t ordinary[];
    extern uint64_t walk_flags(struct M68KState *, void *, uintptr_t, uint32_t,
                               struct Result *, uint32_t *);
    for (unsigned budget=0;budget<=CHAIN_HOPS;budget++) {
        setup(1);
        chain_publish(&cache,4096,(uintptr_t)ordinary);
        cache.remaining=budget;
        struct Result r;
        uint64_t result=walk(&cpu,ordinary,(uintptr_t)ordinary,4096,&r);
        assert((result>>32)==1+budget/4 && cache.remaining==budget%4);
    }
    /* ring1[0] takes a joined exit to pc(1). Return via an ordinary
     * exit to pc(0), testing both phases and every residual budget. */
    uint8_t *targets[]={ring1,ordinary};
    for (unsigned start=0;start<2;start++) {
        for (unsigned budget=0;budget<=CHAIN_HOPS;budget++) {
            setup(1);
            chain_publish(&cache,pc(1),(uintptr_t)ordinary);
            unsigned left=budget, last=start, blocks=1;
            while (left >= (last ? 4u : 1u)) {
                left-=last ? 4u : 1u;
                last^=1;
                ++blocks;
            }
            struct Result r;
            for (unsigned bits=0;bits<16;bits++) {
                uint32_t flags=bits<<28;
                cache.remaining=budget;
                uint64_t v=walk_flags(&cpu,targets[start],(uintptr_t)targets[start],
                                      pc(start),&r,&flags);
                assert(flags==(bits<<28));
                assert(v>>32==blocks && (uint32_t)v==pc(last^1));
                assert(r.last==pc(last) && r.entry==(uintptr_t)targets[last]);
                assert(cache.remaining==left);
            }
        }
    }
    /* Drop the ordinary block, then publish its replacement at the
     * same guest PC. A stale link would take the old back edge. */
    setup(1);
    chain_publish(&cache,pc(1),(uintptr_t)ordinary);
    chain_drop(&cache,pc(1));
    check(0,0);
    chain_publish(&cache,pc(1),(uintptr_t)block(1,1));
    cache.remaining=2;
    check(2,0);
    puts("Weighted chains: mixed budgets, NZCV and replaced targets passed");
#endif
    setup(1); check(CHAIN_HOPS,0); check(0,0);
    setup(1); check(0,1);
    cpu.INT64=1; check(0,0); cpu.INT64=0;
    frame++; check(0,0);
    setup(1);
    cpu.THROTTLE=1;
    chain_begin(&cpu,&cache,&frame,frame,0); check(0,0);
    cpu.THROTTLE=0;
    chain_begin(&cpu,&cache,&frame,frame,SR_T0); check(0,0);
    chain_begin(&cpu,&cache,&frame,frame,SR_T1); check(0,0);
    assert(chain_slot(&cache,pc(1))!=chain_slot(&cache,pc(1)+512));
    setup(1); chain_drop(&cache,pc(3)); check(2,0);
    check_all_sets();
    check_replacement();
    check_overflow();
    check_relocation();
    check_churn();
    puts("Chaining guards, skewed invalidation, overflow, relocation, replacement and recovery passed");
    double sample[MODES][SAMPLES];
    unsigned calls[MODES];
    for (int i=0;i<SAMPLES;i++) for(int j=0;j<MODES;j++) {
        int m=(i+j)%MODES;
        sample[m][i]=bench(m,&calls[m]);
    }
    const char *name[]={"warm","2-way","arithmetic","3-way","4-way","8-way","high aliases","both indices","aligned","triple"};
    for (int i=0;i<MODES;i++) qsort(sample[i],SAMPLES,sizeof(double),cmp);
    for (int i=0;i<MODES;i+=2)
        printf("%s median ns/block: LRU %.3f chain %.3f dispatches %u\n",
               name[i/2],sample[i][SAMPLES/2],sample[i+1][SAMPLES/2],calls[i+1]);
}
#endif
