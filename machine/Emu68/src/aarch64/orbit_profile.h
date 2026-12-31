/* SPDX-License-Identifier: MPL-2.0
 * Read-only guest window for the private CM5 trial. Only fixed events
 * on the emulation core, with one snapshot at each end of a grid. */
extern uint32_t thea_jit_total;
volatile uint32_t orbit_dispatch, orbit_requests;
volatile uint32_t orbit_runs, orbit_ops, orbit_mul_long, orbit_imm, orbit_reg, orbit_cmp;
static uint32_t orbit_result[15];
static void orbit_snapshot(int finish)
{
    uint64_t ticks, cycles, insns, branches, misses, refills;
    if (!finish) {
        /* Leave event counters 0 and 1 for the existing cache probes. */
        __asm__ volatile(
            "msr pmevtyper2_el0,%0; msr pmevtyper3_el0,%1;"
            "msr pmevtyper4_el0,%2; msr pmevtyper5_el0,%3;"
            "msr pmcntenset_el0,%4; isb"
            :: "r"(8ULL),"r"(0x12ULL),"r"(0x10ULL),"r"(1ULL),"r"(60ULL) : "memory");
    }
    __asm__ volatile(
        "isb; mrs %0,cntvct_el0; mrs %1,pmccntr_el0; mrs %2,pmevcntr2_el0;"
        "mrs %3,pmevcntr3_el0; mrs %4,pmevcntr4_el0; mrs %5,pmevcntr5_el0; isb"
        : "=r"(ticks),"=r"(cycles),"=r"(insns),"=r"(branches),"=r"(misses),"=r"(refills)
        :: "memory");
    if (finish)
        __asm__ volatile("msr pmcntenclr_el0,%0; isb" :: "r"(60ULL) : "memory");
    uint32_t sample[]={ticks,cycles,insns,branches,misses,refills,
                       orbit_dispatch,orbit_requests,thea_jit_total,
                       orbit_runs,orbit_ops,orbit_mul_long,orbit_imm,orbit_reg,orbit_cmp};
    for (unsigned i=0;i<15;i++)
        orbit_result[i]=sample[i]-(finish ? orbit_result[i] : 0);
}
