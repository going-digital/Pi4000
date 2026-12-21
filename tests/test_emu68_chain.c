/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "support.h"
#include "M68k.h"
#include "config.h"
#include "jit_chain.h"

enum { MODES = 12, SAMPLES = 9, BLOCKS = 1800000 };

static unsigned pc(unsigned i) { return 4096 + 16*(i%8); }
static unsigned conflicts(unsigned mode)
{
    static const unsigned sizes[] = {0, 2, 0, 3, 4, 8};
    return sizes[mode/2];
}

static unsigned address_of(unsigned mode, unsigned i)
{
    unsigned count = conflicts(mode);
    /* 0x202 changes the same bits in each byte, cancelling in the fold. */
    return count ? 4096 + 514*(i%count) : pc(i);
}

#ifdef GENERATE
void kprintf(const char *fmt, ...) { abort(); }
int main(void)
{
    uint32_t code[128];
    struct TranslatorContext ctx = {.tc_CodePtr=code,.tc_CodeEnd=code+128};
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
            printf("mov w9,#%d\nadd w6,w6,#1\n",address_of(mode, i+1));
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
extern uint64_t walk(struct M68KState *, void *, uintptr_t, uint32_t,
                     struct Result *);
static struct ChainCache cache;
static struct M68KState cpu;
static volatile uint32_t frame;
static uint8_t *block(unsigned mode,unsigned i)
{
    static uint8_t *const rings[]={ring0,ring1,ring2,ring3,ring4,ring5,
                                   ring6,ring7,ring8,ring9,ring10,ring11};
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
    unsigned a=pc(1), b=a+514, c=b+514, d=c+514;
    uintptr_t real=(uintptr_t)block(1,1), wrong=(uintptr_t)ring1;
    setup(1);
    chain_publish(&cache,b,wrong);
    check(CHAIN_HOPS,0); /* a in second way */
    chain_begin(&cpu,&cache,&frame,frame,0);
    chain_drop(&cache,c);
    chain_drop(&cache,b);
    check(CHAIN_HOPS,0); /* a promoted */
    setup(1);
    chain_publish(&cache,b,wrong);
    chain_drop(&cache,a);
    check(0,0);
    chain_publish(&cache,a,wrong);
    chain_publish(&cache,a,real);
    check(CHAIN_HOPS,0);
    setup(1);
    chain_publish(&cache,a,wrong);
    chain_publish(&cache,b,wrong);
    chain_publish(&cache,a,real);
    check(CHAIN_HOPS,0); /* second-way entry updated in place */
    setup(1);
    chain_publish(&cache,b,wrong);
    chain_publish(&cache,c,wrong);
    check(0,0);
    struct ChainSet *set=chain_slot(&cache,a);
    for (unsigned i=0;i<CHAIN_HOLD;i++) {
        chain_publish(&cache,a,real);
        assert(set->first.pc==c && set->second_pc==b);
    }
    chain_publish(&cache,a,real);
    assert(set->first.pc==a && set->second_pc==c);
    for (unsigned i=0;i<=CHAIN_HOLD;i++) chain_publish(&cache,d,wrong);
    assert(set->first.pc==d && set->second_pc==a);
    chain_drop(&cache,d);
    assert(!set->hold && !set->second_entry);
    check(CHAIN_HOPS,0);
    setup(1);
    chain_publish(&cache,b,wrong);
    chain_clear(&cache);
    cache.remaining=CHAIN_HOPS;
    check(0,0);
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
    else if (conflicts(mode)<=2) assert(calls*(1+CHAIN_HOPS)==done);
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
    puts("Chaining guards, two-way invalidation, replacement and recovery passed");
    double sample[MODES][SAMPLES];
    unsigned calls[MODES];
    for (int i=0;i<SAMPLES;i++) for(int j=0;j<MODES;j++) {
        int m=(i+j)%MODES;
        sample[m][i]=bench(m,&calls[m]);
    }
    const char *name[]={"warm","2-way","arithmetic","3-way","4-way","8-way"};
    for (int i=0;i<MODES;i++) qsort(sample[i],SAMPLES,sizeof(double),cmp);
    for (int i=0;i<MODES;i+=2)
        printf("%s median ns/block: LRU %.3f chain %.3f dispatches %u\n",
               name[i/2],sample[i][SAMPLES/2],sample[i+1][SAMPLES/2],calls[i+1]);
}
#endif
