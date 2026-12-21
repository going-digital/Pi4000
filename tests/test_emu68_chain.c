/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "support.h"
#include "M68k.h"
#include "config.h"
#include "jit_chain.h"

#ifdef GENERATE
void kprintf(const char *fmt, ...) { abort(); }
int main(void)
{
    uint32_t code[128];
    struct TranslatorContext ctx = {.tc_CodePtr=code,.tc_CodeEnd=code+128};
    /* Darwin reserves x18, so use w9 for the guest PC. */
    emit_chain(&ctx, 9);
    /* Four modes compare warm and colliding dispatch. Two more add
     * 16 dependent arithmetic operations to each warm block. */
    assert(ctx.tc_CodePtr-code+18<=64);
    puts(".text\n.globl _walk\n_walk:\n"
         "mov v20.d[1],x0\nmov x12,x2\nmov x8,x4\nmov w6,#0\nmov w10,#0\nstr x30,[sp,#-16]!\n"
         "mov v19.s[3],w3\nblr x1\nmov w0,w9\norr x0,x0,x6,lsl #32\n"
         "mov w1,v19.s[3]\nstr w1,[x8]\nstr w10,[x8,#4]\nstr x12,[x8,#8]\nldr x30,[sp],#16\nret");
    for (int mode=0;mode<6;mode++) {
        printf(".p2align 8\n.globl _ring%d\n_ring%d:\n",mode,mode);
        for (int i=0;i<8;i++) {
            printf("mov w9,#%d\nadd w6,w6,#1\n",mode/2!=1 ? 4096+16*((i+1)%8) : 4096+514*((i+1)%2));
            if (mode>=4)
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
extern uint8_t ring0[], ring1[], ring2[], ring3[], ring4[], ring5[];
extern uint64_t walk(struct M68KState *, void *, uintptr_t, uint32_t,
                     struct Result *);
static struct ChainCache cache;
static struct M68KState cpu;
static volatile uint32_t frame;
static unsigned pc(unsigned i) { return 4096+16*(i%8); }
static unsigned address_of(int mode,unsigned i) { return mode/2!=1 ? pc(i) : 4096+514*(i%2); }
static uint8_t *block(unsigned mode,unsigned i)
{
    static uint8_t *const rings[]={ring0,ring1,ring2,ring3,ring4,ring5};
    return rings[mode]+256*(i%8);
}

static void setup(int mode)
{
    chain_clear(&cache);
    chain_begin(&cpu,&cache,&frame,frame,0);
    if (!(mode&1)) cpu.Chain=NULL;
    for (unsigned i=0;i<(mode/2!=1?8:2);i++) {
        unsigned addr=address_of(mode,i);
        uintptr_t entry=(uintptr_t)block(mode,i);
        LRU_cache[ADDR_2_SET(addr)*EMU68_LRU_WAY_COUNT]=(struct Entry){addr,(void*)entry};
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

static double bench(int mode)
{
    setup(mode);
    unsigned calls=0, work=0;
    uint32_t address=pc(0);
    unsigned done=0;
    uint64_t t=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    while (done<1800000) {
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
    assert(address==address_of(mode,done) && done==1800000);
    assert(work==(mode>=4 ? done*16 : 0));
    assert(calls==(mode==1 || mode==5 ? done/(1+CHAIN_HOPS) : done));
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
    setup(1); chain_publish(&cache,pc(1)+514,(uintptr_t)ring1); check(0,0);
    setup(1); chain_clear(&cache); cache.remaining=CHAIN_HOPS; check(0,0);
    puts("Chained exits, budget, interrupt, frame, collision and invalidation passed");
    double sample[6][9];
    for (int i=0;i<9;i++) for(int j=0;j<6;j++) {
        int m=(i+j)%6;
        sample[m][i]=bench(m);
    }
    for (int i=0;i<6;i++) qsort(sample[i],9,sizeof(double),cmp);
    printf("Median ns/block: LRU %.3f, warm chain %.3f, collision LRU %.3f, collision chain %.3f, arithmetic LRU %.3f, arithmetic chain %.3f\n",
        sample[0][4],sample[1][4],sample[2][4],sample[3][4],sample[4][4],sample[5][4]);
}
#endif
