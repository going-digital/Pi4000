/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "M68k.h"
#include "m68060.h"

typedef void op(void);
extern op swap16, fp16, fp1, read_pcr, write_pcr, read_bus, write_bus, read_mmusr, read_isp, write_msp;
struct result { uint32_t d0, sr, pc, vector; double fp0; };
extern void run(struct M68KState *, op *, unsigned, struct result *);
static struct M68KState state;

static struct result once(op *fn, uint32_t data, uint32_t sr, unsigned vector)
{
    struct result r = {data, sr};
    run(&state, fn, 1, &r);
    assert(r.vector == vector);
    return r;
}

static void check(void)
{
    unsigned removed=0, muldiv=0, plpa=0;
    for (unsigned op=0; op<65536; ++op) {
        removed += m060_removed0(op);
        muldiv += m060_muldiv(op);
        plpa += m060_plpa(op);
    }
    assert(removed == 4*8*8 + 3*28 + 2);
    assert(muldiv == 2*(8+45) && plpa == 16);
    assert(m060_removed0(0x0108) && m060_removed0(0x0efc));
    assert(!m060_removed0(0x06d0) && !m060_muldiv(0x4c08));
    assert(m060_wide_operand(0x1402) && !m060_wide_operand(0x1002));
    assert(m060_plpa(0xf588) && m060_plpa(0xf5cf) && !m060_plpa(0xf548));
    once(write_pcr, ~0u, 0, 0x20);
#ifdef CM5_68060
    extern op save_guard;
    assert(state.PCR == 0);
    state.PCR = M060_PCR_RESET;
    assert(once(read_pcr, 0, SR_S, 0).d0 == 0x04300000);
    assert(once(read_pcr, 42, 0, 0x20).d0 == 42);
    for (unsigned i = 0; i < 32; ++i) {
        unsigned bit = 1u << i;
        once(write_pcr, bit, SR_S, 0);
        assert(once(read_pcr, 0, SR_S, 0).d0 == (0x04300000 | (bit & 0x83)));
    }
    once(save_guard, 0, SR_S, 0);
    once(save_guard, 0, 0, 0x20);
    assert(!state.FPActive && !state.FPFrame);
    assert(once(fp1, 0, 0, 0).fp0 == 1);
    assert(state.FPActive);
    assert(state.FPFrame == 0x6000);
    assert(once(write_pcr, ~0u, SR_S, 0).pc == 4);
    assert(once(read_pcr, 0, SR_S, 0).d0 == 0x04300083);
    assert(!state.FPActive && state.FPFrame == 0x6000);
    once(save_guard, 0, SR_S, 0x402c);
    extern op fp_inline;
    op *blocks[] = {fp1, fp16, fp_inline};
    state.FPFrame = 0;
    for (unsigned i = 0; i < sizeof(blocks)/sizeof(*blocks); ++i) {
        struct result disabled = once(blocks[i], 0, 0, 0x402c);
        assert(disabled.fp0 == 0 && disabled.pc == 4);
        assert(state.FPFrame == 0);
    }
    once(write_pcr, 1, SR_S, 0);
    assert(once(fp1, 0, 0, 0).fp0 == 1);
    assert(once(fp16, 0, 0, 0).fp0 == 16);
    /* Invalidate on a write even when DFP stays clear. Exercise first
       use after a NULL restore with no exit allocation available. */
    once(write_pcr, 0, SR_S, 0);
    assert(!state.FPActive);
    state.FPFrame = 0;
    assert(once(fp_inline, 0, 0, 0).fp0 == 1);
    assert(state.FPActive && state.FPFrame == 0x6000);
    once(write_bus, ~0u, SR_S, 0);
    assert(once(read_bus, 0, SR_S, 0).d0 == 0xa0000000);
    state.BUSCR = m060_shadow_locks(state.BUSCR);
    once(write_bus, 0, SR_S, 0);
    assert(once(read_bus, 0, SR_S, 0).d0 == 0x50000000);
    once(read_isp, 0, SR_S, 0x10);
    once(write_msp, 0, SR_S, 0x10);
    once(read_mmusr, 0, SR_S, 0x10);
#else
    once(read_pcr, 0, SR_S, 0x10);
    once(write_bus, ~0u, SR_S, 0x10);
    once(read_mmusr, 0, SR_S, 0);
#endif
}

static int cmp(const void *a, const void *b)
{
    double x=*(const double *)a, y=*(const double *)b;
    return (x>y) - (x<y);
}

static void measure(const char *name, op *fn, unsigned n)
{
    double samples[11];
    unsigned reps = 16000000 / n;
    for (int i=-1; i<11; ++i) {
        struct result r = {0x12345678, SR_S};
        uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        run(&state, fn, reps, &r);
        uint64_t elapsed = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start;
        assert(!r.vector && r.d0 == 0x12345678);
        assert(r.fp0 == (fn == swap16 ? 0 : n * reps));
        if (i>=0) samples[i] = (double)elapsed/(n*reps);
    }
    qsort(samples, 11, sizeof(double), cmp);
    printf("%s %.3f ns/op (median, range %.3f to %.3f)\n",
           name, samples[5], samples[0], samples[10]);
}

int main(void)
{
    check();
    puts("Control and decode checks passed");
    measure("SWAP x16", swap16, 16);
    measure("FADD x16", fp16, 16);
    measure("FADD x1 ", fp1, 1);
}
