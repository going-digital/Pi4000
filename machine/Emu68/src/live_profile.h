/* SPDX-License-Identifier: MPL-2.0
 * Execution core is the sole writer. Publish immutable frames to the lab. */
#define LIVE_FRAMES 320
#define LIVE_BINS 84
uint32_t live_anchor;
struct live_sample {
    uint32_t scale_hi,scale_lo,start,end,rows,dispatch,requests,runs,ops;
    uint32_t column,row,compare,body,resume_loop,resume_update;
    uint32_t visits[LIVE_BINS],slow[LIVE_BINS];
};
static struct live_sample live_frames[LIVE_FRAMES];
static unsigned live_count,live_row;

/* WP180: sample on the emulation core, outside the generated code.
 * Reserve events 0/1 for the cache probes. Only row 199 refreshes
 * the end snapshot so no work between zooms is charged to the grid. */
static uint32_t live_start[5], live_pmu[LIVE_FRAMES][5];
/* Compare the register dependency paths on the execution core once,
 * before the first sample. No guest state or addresses are inputs. */
uint32_t live_chain[3];
static void live_chains(void)
{
    uint64_t start,end,saved;
    unsigned n;
#define MEASURE(slot,sequence) do { \
    n=4096; \
    __asm__ volatile( \
        "mrs %2,fpsr; fmov d0,#0.25; fmov d1,#0.125;" \
        "fmov d2,#-0.125; fmov d3,#0.25; fmov d7,#2.0;" \
        "isb; mrs %0,pmccntr_el0; isb; 1: " sequence \
        "subs %w3,%w3,#1; b.ne 1b; isb; mrs %1,pmccntr_el0; msr fpsr,%2" \
        : "=&r"(start),"=&r"(end),"=&r"(saved),"+r"(n) :: \
        "v0","v1","v2","v3","v4","v5","v6","v7","cc","memory"); \
    live_chain[slot]=end-start; \
} while (0)
#define PRODUCTS "fmul d4,d0,d0; fmul d5,d1,d1; fmul d6,d0,d1;" \
    "fcvt s4,d4; fcvt s5,d5; fcvt s6,d6;" \
    "fcvt d4,s4; fcvt d5,s5; fcvt d6,s6;"
#define REAL_STEP "fadd d0,d4,d2; fsub d0,d0,d5;"
    MEASURE(0,"fmul d0,d0,d0; fcvt s0,d0; fcvt d0,s0;"
              "fadd d0,d0,d2; fsub d0,d0,d1;");
    MEASURE(1,PRODUCTS "fadd d1,d6,d6; fadd d1,d1,d3;" REAL_STEP);
    MEASURE(2,PRODUCTS "fmadd d1,d6,d7,d3;" REAL_STEP);
#undef REAL_STEP
#undef PRODUCTS
#undef MEASURE
}

static void live_snapshot(unsigned index, int begin)
{
    if (begin && !index) live_chains();
    uint64_t cycles, insns, branches, misses, refills;
    if (begin && !index)
        __asm__ volatile(
            "msr pmevtyper2_el0,%0; msr pmevtyper3_el0,%1;"
            "msr pmevtyper4_el0,%2; msr pmevtyper5_el0,%3;"
            "msr pmcntenset_el0,%4; isb"
            :: "r"(8ULL),"r"(0x12ULL),"r"(0x10ULL),"r"(1ULL),"r"(60ULL) : "memory");
    __asm__ volatile(
        "isb; mrs %0,pmccntr_el0; mrs %1,pmevcntr2_el0;"
        "mrs %2,pmevcntr3_el0; mrs %3,pmevcntr4_el0; mrs %4,pmevcntr5_el0; isb"
        : "=r"(cycles),"=r"(insns),"=r"(branches),"=r"(misses),"=r"(refills)
        :: "memory");
    uint32_t sample[]={cycles,insns,branches,misses,refills};
    for (unsigned j=0;j<5;j++) {
        if (begin) live_start[j]=sample[j];
        else live_pmu[index][j]=sample[j]-live_start[j];
    }
}

/* No following row zero on the final zoom. Sample the clock sparsely
 * outside the function and publish only after the last row is idle. */
static inline __attribute__((always_inline)) void live_idle(void)
{
    static unsigned poll;
    if (live_row!=199 || (++poll&1023)) return;
    uint64_t now;
    __asm__ volatile("mrs %0,cntvct_el0":"=r"(now));
    unsigned i=live_count;
    if (i<LIVE_FRAMES && (uint32_t)(now-live_frames[i].end)>27000000) {
        live_row=0;
        __atomic_store_n(&live_count,i+1,__ATOMIC_RELEASE);
    }
}

static inline __attribute__((always_inline)) void live_visit(uint32_t pc,unsigned row,
    uint64_t scale,uint32_t tick,unsigned request)
{
    unsigned i=live_count;
    if (i>=LIVE_FRAMES) return;
    struct live_sample *s=live_frames+i;
    if (!row && live_row==199) {
        __atomic_store_n(&live_count,++i,__ATOMIC_RELEASE);
        if (i>=LIVE_FRAMES) return;
        s=live_frames+i;
    }
    if (!s->rows) {
        if (row) return;
        s->scale_hi=scale>>32;
        s->scale_lo=scale;
        live_snapshot(i,1);
        s->start=tick;
        s->rows=1;
    } else if (live_row!=row) ++s->rows;
    if (row==199) live_snapshot(i,0);
    live_row=row;
    s->end=tick;
    unsigned bin=(pc-live_anchor+28)/2;
    ++s->dispatch;
    ++s->visits[bin];
    if (request) {
        ++s->requests;
        ++s->slow[bin];
    }
}

void live_software(uint32_t pc,uint32_t next,unsigned n)
{
    if (!live_anchor || live_count>=LIVE_FRAMES || pc-live_anchor+28>=168) return;
    struct live_sample *s=live_frames+live_count;
    if (!s->rows) return;
    ++s->runs;
    s->ops+=n;
    if (pc==live_anchor+4) ++s->column;
    else if (pc==live_anchor-24) ++s->row;
    else if (pc==live_anchor+50) ++s->compare;
    else ++s->body;
    if (next==live_anchor+26) ++s->resume_loop;
    if (next==live_anchor+62) ++s->resume_update;
}

unsigned live_report(uint32_t index,uint32_t *out,unsigned pmu)
{
    unsigned count=__atomic_load_n(&live_count,__ATOMIC_ACQUIRE);
    out[0]=count;
    if (index>=count) return 1;
    const struct live_sample *s=&live_frames[index];
    __builtin_memcpy(out+1,s,sizeof(*s));
    unsigned words=1+sizeof(*s)/4;
    if (pmu) {
        __builtin_memcpy(out+words,live_pmu[index],sizeof(live_pmu[index]));
        words+=5;
    }
    return words;
}
