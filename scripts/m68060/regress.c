/* SPDX-License-Identifier: MPL-2.0 */
#include <stdio.h>
#include <time.h>
#include <assert.h>
#include <stddef.h>
#include "M68k.h"
#include "m68k_frame.h"
typedef void block(void);
extern block add, sub, mixed, quick, memory, mul32, float_add;
struct result {
    uint32_t d0, d1, sr, pc, vector, ram[3];
    double fp0, fp1;
    uint32_t ea, a0, a5, fpsr;
    double fp2_7[6];
    unsigned char extended[96];
    uint32_t fpiar, start_pc, fpcr, d7;
    uint32_t sp_offset, stack[5];
    uint32_t usp, isp, enter;
    uint32_t vectors[256], supervisor[64], frame_pc;
    uint64_t instructions;
};
_Static_assert(offsetof(struct result, fpiar) == 208);
_Static_assert(offsetof(struct result, sp_offset) == 224);
_Static_assert(offsetof(struct result, fp0) == 32);
_Static_assert(offsetof(struct result, fp2_7) == 64);
_Static_assert(offsetof(struct result, usp) == 248 && offsetof(struct result, enter) == 256);
_Static_assert(offsetof(struct result, frame_pc)==1540);
_Static_assert(offsetof(struct result, instructions)==1544);
static struct M68KState cpu;

/* Bind the production entry code to a bounded guest arena. The low 32
 * bits are the guest addresses, as in the native FMOVEM tests. */
uint64_t native_enter(uint32_t sr, uint32_t type, uint32_t first, uint32_t second,
                      uint32_t pc, uint32_t sp, uint32_t isp, struct result *r)
{
    uintptr_t ram = (uintptr_t)r & ~(uintptr_t)UINT32_MAX;
    uintptr_t top = ram + ((sr & SR_S) ? sp : isp);
    assert(top >= (uintptr_t)r->supervisor + 16 && top <= (uintptr_t)(r->supervisor + 64));
    assert(ram + cpu.VBR == (uintptr_t)r->vectors && !(type & 3) && (type & 4095) < 1024);
    sr = m68k_enter_exception(&cpu, sr, type, first, second, &pc, &sp, isp, &r->usp, ram);
    r->sp_offset = sp - (uint32_t)(uintptr_t)r;
    return ((uint64_t)pc << 32) | sr;
}
extern void execute(struct M68KState *, block *, struct result *);
static unsigned swap_cv(unsigned sr) { return (sr & ~3u) | ((sr & 1) << 1) | ((sr & 2) >> 1); }
static struct result run(block *fn, uint32_t a, uint32_t b, unsigned sr)
{
    struct result r = {a, b, swap_cv(sr), 0, 0, {7, 8, 9}, 1.5, 2.25};
    execute(&cpu, fn, &r);
    r.sr = swap_cv(r.sr);
    return r;
}
#include "entry.h"
static unsigned nz(uint32_t x) { return !x ? 4 : (x >> 31) * 8; }
static uint32_t digest;
static void record(struct result r)
{
    digest = ((digest << 5) | (digest >> 27)) ^ r.d0 ^ (r.sr & 31);
}
static void arithmetic(uint32_t x, int negative)
{
    uint32_t k = 0x12345678;
    uint32_t z = negative ? x - k : x + k;
    unsigned carry = negative ? x < k : z < x;
    unsigned overflow = ((x ^ z) & (negative ? x ^ k : ~(x ^ k))) >> 31;
    unsigned flags = nz(z) | (overflow << 1) | (carry * 17);
    struct result r = run(negative ? sub : add, x, 0, 0x201f);
    record(r);
    if (r.d0 != z || r.sr != (0x2000 | flags))
        fprintf(stderr, "x=%08x sub=%d got %08x/%04x expected %08x/%04x\n", x, negative, r.d0, r.sr,
                z, 0x2000 | flags);
    assert(r.d0 == z && r.sr == (0x2000 | flags) && r.pc == 6 && !r.vector);
}
static void measure(block *fn, const char *label, int inexact)
{
    struct result r = {.fp0 = inexact, .fp1 = inexact ? 0x1p-54 : 1};
    execute(&cpu, fn, &r);
    assert(!r.vector && r.fp0 == (inexact ? 1 : 16) && r.pc == 64);
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    assert((r.fpsr & 0xffff) == (inexact ? 0x208 : 0));
#endif
    double samples[7];
    for (int i = 0; i < 7; ++i) {
        uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        for (int j = 0; j < 125000; ++j)
            execute(&cpu, fn, &r);
        double t = (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 2000000.0;
        int k = i;
        while (k && samples[k-1] > t) {
            samples[k] = samples[k-1];
            --k;
        }
        samples[k] = t;
    }
    assert(r.fp0 == (inexact ? 1 : 14000016) && !r.vector);
    printf("%s FADD x16 %s %.3f ns/op (median)\n", label, inexact ? "inexact" : "exact", samples[3]);
}

#if defined(CM5_68060) && !defined(CM5_FAST_FP)
static void check_vectors(void)
{
    extern block vector_issue, vector_wait, vector_handler, vector_retry, post_single, save;
    struct result r;
    init_guest(&r, 0x2700);
    r.d0 = 0x400;
    r.fp0 = 7;
    r.pc = 0x806a;
    step(&r, vector_issue);
    assert(!r.vector && r.pc == 0x8072 && !r.d7 && r.fp0 == 7);
    assert(r.fpcr == 0x400 && r.fpiar == 0x806e && (r.fpsr & 0xffff) == 0x410);
    step(&r, vector_wait);
    check_entry(&r, 0x2700, 0xc8, 0x8074);
    assert(r.d7 == 1);
    step(&r, vector_handler);
    assert(!r.vector && r.ram[0] == 0xe002 && !r.ram[1] && !r.ram[2]);
    assert(r.d1 == 0x806e && (r.d0 & 0xffff) == 0x410);
    check_return(&r, 0x2700, 0x8074);
    step(&r, vector_retry);
    assert(!r.vector && r.pc == 0x8078 && r.fp0 == 7);

    init_guest(&r, 1);
    r.pc = 0x9000;
    r.d0 = 0x200;
    r.fp0 = 1 + 0x1p-24;
    step(&r, post_single);
    check_entry(&r, 1, 0x30c4, 0x9008);
    assert(frame_word(&r, 8, 4) == guest(r.ram));
    assert(r.ram[0] == 0x3f800000 && r.a0 == guest(r.ram) + 4);
    step(&r, save);
    assert(r.ram[0] == 0xe001);
    check_return(&r, 1, 0x9008);
    puts("CheckVectors FDIV/FSAVE/RTE/FNOP and format-3 post-instruction return passed");
}

static void delivery(void)
{
    extern block trap_div, trap_mul, trap_sqrt, trap_same, trap_memory, trap_late, round_add;
    extern block save, restore;
    extern block trap_int, trap_trunc, trap_bsun, post_integer, post_single, post_byte, post_word;
    for (int word = 0; word < 2; ++word) {
        struct result narrow = {.d0 = 0x2000, .fp0 = word ? 32768 : 128};
        execute(&cpu, word ? post_word : post_byte, &narrow);
        assert(narrow.vector == 0x30d0 && narrow.pc == 8 && (narrow.fpsr & 0x2000));
        assert((run(save, 0, 0, SR_S).ram[0] & 65535) == 0xe004);
    }
    struct result post = {.d0 = 0x0200, .fp0 = 1.5};
    execute(&cpu, post_integer, &post);
    assert(post.vector == 0x30c4 && post.d1 == 2 && post.pc == 8 && post.fpiar == 4);
    assert(run(save, 0, 0, SR_S).ram[0] == 0xe001);
    post = (struct result){.d0 = 0x0200, .fp0 = 1 + 0x1p-24};
    execute(&cpu, post_single, &post);
    assert(post.vector == 0x30c4 && post.pc == 8 && post.ram[0] == 0x3f800000);
    assert(post.ea == (uint32_t)(uintptr_t)post.ram && post.a0 == post.ea + 4);
    assert(run(save, 0, 0, SR_S).ram[0] == 0xe001);
    struct result branch = {.d0 = 0x8000, .fpsr = 0x01000000};
    execute(&cpu, trap_bsun, &branch);
    assert(branch.vector == 48 * 4 && branch.pc == 4 && branch.fpiar == 4);
    assert(branch.fpsr == 0x01008080 && cpu.FPException[0] == 0xe000);
    assert(run(save, 0, 0, SR_S).ram[0] == 0xe000);
    extern block trap_move, trap_abs, trap_neg, trap_cmp, trap_tst;
    double snan = __builtin_nans("9");
    struct {
        block *op;
        unsigned mask, code;
        double left, right;
    } cases[] = {
        {round_add, 0x0200, 1, 1, 0x1p-54},
        {trap_int, 0x0200, 1, 0, 1.5},
        {trap_trunc, 0x0200, 1, 0, -1.5},
        {trap_div, 0x0400, 2, 1, -0.0},
        {trap_mul, 0x0a00, 3, 0x1p-1022, 0x1p-53},
        {trap_sqrt, 0x2000, 4, 17, -1},
        {trap_mul, 0x1200, 5, 0x1p1023, 2},
        {round_add, 0x6000, 6, 17, snan},
        {trap_move, 0x4000, 6, 17, snan},
        {trap_abs, 0x4000, 6, 17, snan},
        {trap_neg, 0x4000, 6, 17, snan},
        {trap_cmp, 0x4000, 6, 17, snan},
        {trap_tst, 0x4000, 6, 17, snan},
        {trap_same, 0x2000, 4, 0, 9},
        {trap_memory, 0x0400, 2, 5, 9},
        {trap_late, 0x0400, 2, 5, 0},
        {trap_mul, 0x0200, 1, 0x1p1023, 2},
    };
    for (unsigned i = 0; i < sizeof(cases)/sizeof(*cases); ++i) {
        unsigned code = cases[i].code;
        struct result r = {.d0 = cases[i].mask, .fp0 = cases[i].left, .fp1 = cases[i].right,
                           .fp2_7 = {2, 3, 4, 5}};
        execute(&cpu, cases[i].op, &r);
        assert(!r.vector && r.fpiar == (cases[i].op == trap_late ? 8 : 4));
        assert(r.pc == r.fpiar + 4 && cpu.FPFrame == 0xe000 && !cpu.FPActive);
        assert((cpu.FPException[0] & 65535) == (0xe000 | code));
        assert(r.fpsr & cases[i].mask);
        if (!(code & 1)) assert(r.fp0 == cases[i].left);
        if (cases[i].op == trap_int) assert(r.fp0 == 2);
        if (cases[i].op == trap_trunc) assert(r.fp0 == -1);
        if (code == 5) assert(__builtin_isinf(r.fp0));
        if (code == 3) assert(r.fp0 == 0);
        if (cases[i].op == trap_late) assert(r.fp2_7[0] == 6 && r.fp2_7[2] == 4);
        if (cases[i].op == trap_div) assert(cpu.FPException[0] == 0x8000e002);
        if (cases[i].op == trap_sqrt)
            assert(cpu.FPException[0] == 0xbfffe004 && cpu.FPException[1] == 0x80000000);
        /* Integer code continues. A pending exception preempts the next
         * FP operation until the handler consumes the frame. */
        assert(run(quick, 0, 0, 0).d0 == 0xfffffffe);
        r = run(float_add, 0, 0, 0);
        assert(r.vector == 4 * (48 + code) && !r.pc && r.fp0 == 1.5);
        assert(run(float_add, 0, 0, 0).vector == r.vector);
        r = run(save, 0, 0, SR_S);
        assert(!r.vector && !__builtin_memcmp(r.ram, cpu.FPException, 12));
        assert(cpu.FPFrame == 0x6000);
        execute(&cpu, restore, &r);
        assert(cpu.FPFrame == 0xe000 && !cpu.FPActive);
        assert(run(float_add, 0, 0, 0).vector == 4 * (48 + code));
        assert(!run(save, 0, 0, SR_S).vector);
        r = run(float_add, 0, 0, 0);
        assert(!r.vector && r.fp0 == 3.75 && cpu.FPActive);
    }
    struct result r = {.d0 = 0x400, .fp0 = 1, .fp1 = 0x1p-54};
    execute(&cpu, round_add, &r);
    assert(cpu.FPFrame == 0x6000 && (r.fpsr & 0xffff) == 0x208);
    puts("060 vectors 48-54, priority, deferred delivery and EXCP replay passed");
}

static void compare_tracking(void)
{
    extern block status_chain, read_status, memory_boundary, control_boundary;
    struct result mem = {.fp0 = 1, .ram = {0x3f800000}, .fp2_7 = {2, 3, 1, 1}};
    execute(&cpu, memory_boundary, &mem);
    assert(!mem.vector && mem.pc == 12 && mem.fp2_7[0] == 3 && mem.fpsr == 0x10);
    struct result reset = {.fp0 = 1, .d0 = 8, .fp2_7 = {2, 3, 1, 1}};
    execute(&cpu, control_boundary, &reset);
    assert(!reset.vector && reset.pc == 16 && reset.fpsr == 8);
    /* Divide-by-zero, then overflow, then an exact add. Preserve the
     * initial accrued underflow and quotient, clear current exceptions. */
    struct result r = {.fp0 = 1, .fp1 = 0, .fpsr = 0x0055ff20,
                       .fp2_7 = {0x1p1023, 2, 1, 1}};
    struct result snapshot = r;
    execute(&cpu, status_chain, &r);
    assert(r.fpsr == 0x00550078 && r.pc == 12 && !r.vector);
    execute(&cpu, read_status, &snapshot);
    assert(snapshot.d1 == 0x02550430 && snapshot.fpsr == r.fpsr && snapshot.pc == 16);
    r = (struct result){.fp0 = 1, .fp1 = 1, .fp2_7 = {2, 3, 1, 0x1p-54}};
    execute(&cpu, status_chain, &r);
    assert(r.fpsr == 0x208 && r.pc == 12);

    extern block *const trials[32][2];
    static const double values[] = {0, -0., 1, -1, 3, -7, 0x1p-54, 0x1p-1022,
        0x1p-1074, 0x1p1023, __builtin_inf(), -__builtin_inf(), __builtin_nan("")};
    unsigned seed = 60680;
    for (unsigned i = 0; i < 32; ++i) {
        for (unsigned j = 0; j < 512; ++j) {
            struct result a = {.d0 = ((j % 12) << 4) | (j & 16 ? 1u << (8 + j % 8) : 0),
                               .fpsr = seed & 0x0ffffff8, .sr = j & 31};
            for (int k = 0; k < 8; ++k) {
                seed = seed * 1664525u + 1013904223u;
                double v = values[seed % (sizeof(values) / sizeof(*values))];
                if (!k) a.fp0 = v;
                else if (k == 1) a.fp1 = v;
                else a.fp2_7[k-2] = v;
            }
            struct result b = a;
            struct M68KState initial = cpu;
            execute(&cpu, trials[i][0], &a);
            struct M68KState outcome = cpu;
            cpu = initial;
            execute(&cpu, trials[i][1], &b);
            unsigned expected_pc = 4 * (2 + i % 16 + (i >= 16));
            assert(!a.vector && !b.vector && a.pc == b.pc && a.fpiar == b.fpiar);
            assert(cpu.FPFrame == outcome.FPFrame && cpu.FPActive == outcome.FPActive);
            assert(!__builtin_memcmp(cpu.FPException, outcome.FPException, 12));
            if (cpu.FPFrame == 0xe000)
                assert(a.pc == a.fpiar + 4 && a.pc <= expected_pc);
            else
                assert(a.pc == expected_pc);
            cpu = initial;
            assert(a.sr == b.sr);
            assert(a.fpsr == b.fpsr && a.d0 == b.d0 && a.d1 == b.d1);
            assert(!__builtin_memcmp(&a.fp0, &b.fp0, sizeof(a.fp0)));
            assert(!__builtin_memcmp(&a.fp1, &b.fp1, sizeof(a.fp1)));
            assert(!__builtin_memcmp(a.fp2_7, b.fp2_7, sizeof(a.fp2_7)));
        }
    }
    puts("16384 deferred/eager FP comparisons and FPSR boundary checks passed");
}
#endif

#ifdef CM5_68060
static void check_null_stack(void)
{
    extern block stack_save, stack_restore;
    const unsigned top = offsetof(struct result, stack[4]);
    struct result r = {.sr = SR_S, .sp_offset = top - 12,
                       .stack = {0xaabbccdd, 0, 0, 0, 0x11223344},
                       .fpcr = 0x40, .fpsr = 0x410, .fpiar = 0x1000,
                       .fp0 = 7, .fp1 = 42};
    execute(&cpu, stack_restore, &r);
    assert(!r.vector && r.sp_offset == top && !cpu.FPFrame && !cpu.FPActive);
    assert(!r.fpcr && !r.fpsr && !r.fpiar);
    assert(__builtin_isnan(r.fp0) && __builtin_isnan(r.fp1));
    for (int i = 0; i < 6; ++i) assert(__builtin_isnan(r.fp2_7[i]));
    for (int n = 0; n < 2; ++n) {
        r.stack[1] = r.stack[2] = r.stack[3] = ~0u;
        execute(&cpu, stack_save, &r);
        assert(!r.vector && r.sp_offset == top - 12);
        assert(!r.stack[1] && !r.stack[2] && !r.stack[3]);
        assert(r.stack[0] == 0xaabbccdd && r.stack[4] == 0x11223344);
        execute(&cpu, stack_restore, &r);
        assert(!r.vector && r.sp_offset == top && !cpu.FPFrame);
    }
    r.fp0 = 7;
    r.fp1 = 1;
    execute(&cpu, float_add, &r);
    assert(!r.vector && r.fp0 == 8);
    execute(&cpu, stack_save, &r);
    assert(!r.vector && r.sp_offset == top - 12 && r.stack[1] == 0x6000);
    r.stack[1] = 0x4100;
    execute(&cpu, stack_restore, &r);
    assert(r.vector == 14 * 4 && r.sp_offset == top - 12 && r.fp0 == 8);
    r.stack[1] = 0x6000;
    execute(&cpu, stack_restore, &r);
    assert(!r.vector && r.sp_offset == top && r.fp0 == 8);
    assert(r.stack[0] == 0xaabbccdd && r.stack[4] == 0x11223344);
    puts("Check060 NULL FSAVE -(A7), FRESTORE (A7)+ and stack guards passed");
}
#endif

#ifdef CM5_68060
#include "translated.h"
#include "differential.h"
#endif
#ifdef CM5_STRICT_FP
#include "strict.h"
#endif
#ifndef CM5_STRICT_FP
static void upstream_tests(void)
{
    extern block breakpoint;
    struct result fault=run(breakpoint,0,0,0);
    assert(fault.vector==16 && !fault.pc);
    extern block imm_byte, imm_word, rev_right, rev_left, div_long, div_same;
    extern block false_long, false_signal, false_signal_long;
    assert(run(imm_byte, 0, 0, 0).d0 == 0xffffff81);
    assert(run(imm_word, 0, 0, 0).d0 == 0xffff8001);
    const unsigned inputs[] = {0, 0x80000000, 0x01800000, 0x11223344, 0xffffffff};
    for (unsigned i=0; i<5; i++) for (unsigned left=0; left<2; left++) {
        unsigned v=__builtin_bswap32(inputs[i]), w=v&65535;
        unsigned flags=16+(w&0x8000 ? 8 : w ? 0 : 4)+(left ? w&1 : w>>15);
        struct result r=run(left ? rev_left : rev_right, inputs[i], 0, 31);
        assert(r.d0==v && r.pc==6 && r.sr==flags);
    }
    struct result r=run(div_long, 0x80000000, -1, 31);
    assert(r.d0==0x80000000 && r.d1==0xffffffff && (r.sr&19)==18 && r.pc==4);
    r=run(div_same, 0x80000000, -1, 31);
    assert(r.d0==0x80000000 && (r.sr&19)==18);
    r=run(div_long, -17, 5, 31);
    assert(r.d0==(unsigned)-3 && r.d1==(unsigned)-2 && r.sr==24);
    r=run(div_long, 17, 0, 31);
    assert(r.vector==0x2014 && !(r.sr&1) && r.pc==4);
    assert(run(false_long,0,0,0).pc==6);
    assert(run(false_signal,0,0,0).pc==4);
    assert(run(false_signal_long,0,0,0).pc==6);
#ifndef CM5_68060
    extern block ftrap_false, ftrap_word, ftrap_long;
    r=run(ftrap_false,0,0,0);
    assert(!r.vector && r.pc==4);
    r=run(ftrap_word,0,0,0);
    assert(r.vector==0x201c && r.pc==6);
    r=run(ftrap_long,0,0,0);
    assert(r.vector==0x201c && r.pc==8);
#endif
    puts("Upstream integer, fusion and floating-point regressions passed");
}
#endif

#ifdef CM5_68060
static void measure_mixed(block *fn,unsigned count)
{
    struct result r={.fp0=1,.fp1=1,.fp2_7={1,1,1,0}};
    cpu.FPActive=1;
    execute(&cpu,fn,&r);
    assert(!cpu.DispatchRequest && !r.vector && r.pc==count*4 &&
           r.fp1==1 && r.fp2_7[0]==1 && r.fp2_7[1]==1 && r.fp2_7[2]==1);
    double t[7];
    for (int i=0;i<7;i++) {
        uint64_t start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        for (unsigned j=0;j<150000;j++) execute(&cpu,fn,&r);
        t[i]=(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-start)/(150000.0*count);
        for (int j=i;j && t[j]<t[j-1];j--) {
            double x=t[j]; t[j]=t[j-1]; t[j-1]=x;
        }
    }
    printf("Register FADD/FMUL x%u: %.3f ns/op (Mac median)\n",count,t[3]);
    cpu.FPActive=0;
}
#endif
int main(int argc, char **argv)
{
#ifdef CM5_68060
    if (argc==1) {
        extern block mix20,mix32;
        measure_mixed(mix20,20);
        measure_mixed(mix32,32);
    }
#endif
#ifdef CM5_STRICT_FP
    return strict_tests(argc,argv);
#else
    if (argc==1) upstream_tests();
#endif
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    if (argc == 2 && !__builtin_strcmp(argv[1], "--differential")) return differential();
#endif
    uint32_t edges[] = {0, 1, 0xffffffff, 0x80000000, 0x7fffffff, 0x12345678, 0xedcba988};
    for (unsigned i = 0; i < sizeof(edges) / sizeof(*edges); i++) {
        arithmetic(edges[i], 0);
        arithmetic(edges[i], 1);
    }
    digest = 0;
    uint32_t x = 0x610040;
    for (unsigned i = 0; i < 16384; i++) {
        x = x * 1664525u + 1013904223u;
        arithmetic(x, 0);
        arithmetic(x, 1);
        struct result r = run(mixed, x, 0, 31);
        uint32_t z = ~((x >> 16) | (x << 16)) ^ 0xaabbccdd;
        assert(r.d0 == z && r.pc == 10 && r.sr == (16 | nz(z)));
        record(r);
        r = run(memory, x, 0, 31);
        assert(r.d1 == x && r.ram[0] == x && r.ram[1] == 8 && r.pc == 4 && r.sr == (16 | nz(x)));
        record(r);
        r = run(mul32, x, i, 31);
        assert(r.d0 == x * i && r.pc == 4 && !r.vector);
    }
    assert(digest == 0xe5149ba3u);
    printf("Core digest %08x\n", digest);
    struct result r = run(quick, 0, 0, 0);
    assert(r.d0 == 0xfffffffe && r.d1 == 65536 && r.pc == 6);
    extern block iar_roundtrip;
    r = run(iar_roundtrip, 0x89abcdef, 0, 0);
    assert(!r.vector && r.fpiar == 0x89abcdef && r.d1 == r.fpiar);
    r = run(float_add, 0, 0, 0);
    assert(r.fp0 == 3.75 && !r.vector && r.pc == 4);
#ifdef CM5_68060
    extern block round_int, round_ext, round_add, double_add, divide_fp;
    int pos[] = {2, 1, 1, 2}, neg[] = {-2, -1, -2, -1};
    for (int mode = 0; mode < 4; ++mode) {
        for (int sign = 0; sign < 2; ++sign) {
            r = (struct result){.d0 = mode << 4, .fp0 = sign ? -1.5 : 1.5};
            execute(&cpu, round_int, &r);
            assert(!r.vector && (int)r.d1 == (sign ? neg : pos)[mode]);
            r.ram[0] = sign ? 0xffbf : 0xff3f;
            r.ram[1] = 0x80;
            r.ram[2] = 0x1000000;
            execute(&cpu, round_ext, &r);
            double scale = sign ? -1 : 1;
            double up = mode == (sign ? 2 : 3);
            assert(!r.vector && r.fp0 == scale * (1 + up * 0x1p-52));
            r.d0 |= 0x40;
            r.fp0 = scale;
            r.fp1 = scale * 0x1p-24;
            execute(&cpu, round_add, &r);
            assert(r.fp0 == scale * (1 + up * 0x1p-23));
#ifndef CM5_FAST_FP
            assert((r.fpsr & 0xffff) == 0x208);
#endif
            r.fp0 = scale;
            execute(&cpu, double_add, &r);
            assert(r.fp0 == scale * (1 + 0x1p-24));
#ifndef CM5_FAST_FP
            assert((r.fpsr & 0xffff) == 8);
#endif
        }
    }
#ifndef CM5_FAST_FP
    r = (struct result){.fp0 = 1};
    execute(&cpu, divide_fp, &r);
    assert(__builtin_isinf(r.fp0) && (r.fpsr & 0xffff) == 0x410);
    assert((r.fpsr >> 24) == 2);
    r.fp0 = 0;
    execute(&cpu, divide_fp, &r);
    assert(__builtin_isnan(r.fp0) && (r.fpsr & 0xffff) == 0x2090);
    extern block subtract_fp, multiply_fp, root_fp;
    r = (struct result){.fp0 = -0.0, .fp1 = 0.0};
    execute(&cpu, subtract_fp, &r);
    assert((r.fpsr >> 24) == 12 && __builtin_signbit(r.fp0));
    r = (struct result){.fp0 = -0x1p1023, .fp1 = 2};
    execute(&cpu, multiply_fp, &r);
    assert((r.fpsr >> 24) == 10 && (r.fpsr & 0xffff) == 0x1248);
    r = (struct result){.fp0 = 0x1p-1022, .fp1 = 0x1p-53};
    execute(&cpu, multiply_fp, &r);
    assert(r.fp0 == 0 && (r.fpsr & 0xffff) == 0xa28);
    r = (struct result){.fp1 = -1};
    execute(&cpu, root_fp, &r);
    assert(__builtin_isnan(r.fp0) && (r.fpsr & 0xffff) == 0x2080);
    puts("060 FPCR rounding, precision override and FPSR status passed");
#else
    puts("060 fast FPCR rounding and precision override passed");
#endif
    /* Replay Exec's register save across another task's NULL restore. */
    extern block push_fp, pop_fp, save, restore;
    r = run(save, 0, 0, SR_S);
    assert(!r.vector && r.ram[0] == 0x00006000);
    assert(!(r.ram[0] >> 24) && ((r.ram[0] >> 8) & 255) == 0x60);
    r.fp2_7[0] = 654352;
    for (int i = 1; i < 6; ++i) r.fp2_7[i] = -i - 0.25;
    uint32_t addr = (uint32_t)(uintptr_t)r.extended;
    r.a5 = addr + 96;
    execute(&cpu, push_fp, &r);
    assert(!r.vector && r.pc == 4 && r.a5 == addr);
    assert(!__builtin_memcmp(r.extended + 24, "\x40\x12\0\0\x9f\xc1\0\0\0\0\0\0", 12));
    r.ram[0] = 0;
    execute(&cpu, restore, &r);
    assert(!r.vector && __builtin_isnan(r.fp2_7[0]) && !cpu.FPFrame);
    execute(&cpu, pop_fp, &r);
    assert(!r.vector && r.pc == 4 && r.a5 == addr + 96);
    r.ram[0] = 0x6000;
    execute(&cpu, restore, &r);
    assert(!r.vector && r.fp0 == 1.5 && r.fp1 == 2.25 && r.fp2_7[0] == 654352);
    for (int i = 1; i < 6; ++i) assert(r.fp2_7[i] == -i - 0.25);
    puts("Exec 060 IDLE, FMOVEM, NULL and FP0-FP7 restore passed");
    extern block movep, cmp2, cas2, wide, plpa, ptest;
    block *removed[] = {movep, cmp2, cas2, wide};
    for (unsigned i = 0; i < sizeof(removed) / sizeof(*removed); i++) {
        r = run(removed[i], 123, 456, 31);
        assert(r.vector == 244 && !r.pc && r.d0 == 123 && r.sr == 31 && r.ram[0] == 7);
    }
    extern block misaligned;
    r = run(misaligned, 0, 1, 31);
    assert(r.vector == 244 && !r.pc && r.ram[0] == 7 && r.sr == 31);
    extern block flush_all, plpaw, set_tcr, get_tcr;
    assert(run(set_tcr, ~0u, 0, SR_S).pc == 4);
    assert(run(get_tcr, 0, 0, SR_S).d0 == 0xfffe);
    assert(run(flush_all, 0, 0, 0).vector == 32);
    assert(run(flush_all, 0, 0, SR_S).pc == 2);
    assert(run(plpaw, 0, 0, 0).vector == 32);
    assert(run(plpaw, 0, 0, SR_S).pc == 2);
    assert(run(plpa, 0, 0, 0).vector == 32);
    assert(run(plpa, 0, 0, SR_S).pc == 2);
    assert(run(ptest, 0, 0, SR_S).vector == 16);
    r = run(save, 0, 0, SR_S);
    assert(!r.vector && r.ram[0] == 0x6000 && !r.ram[1] && !r.ram[2]);
    assert(run(save, 0, 0, 0).vector == 32);
    extern block fsin_reg, fsin_mem, fsin_disp, fsin_imm, fmovecr, fdbcc, ftrap, dynamic_list,
        ext_imm, fadd_mem;
    r = (struct result){.start_pc=0x12340, .fpiar=0x12338};
    execute(&cpu, fsin_reg, &r);
    assert(r.vector==0x202c && r.pc==0x12344 && r.fpiar==0x12340);
    block *missing[] = {fsin_reg, fsin_mem, fsin_disp, fsin_imm, fmovecr, fdbcc, ftrap};
    unsigned length[] = {4, 4, 6, 12, 4, 6, 8};
    for (unsigned i = 0; i < sizeof(missing) / sizeof(*missing); i++) {
        r = run(missing[i], 7, 6, 31);
        assert(r.vector == 0x202c && !r.fpiar && r.pc == length[i] && r.fp0 == 1.5 && r.sr == 31);
    }
    assert(run(dynamic_list, 0, 0, 0).vector == 240);
    r = run(ext_imm, 0, 0, 0);
    assert(r.vector == 240 && !r.pc);
    extern block restore_post, packed_in, packed_out;
    r = (struct result){.sr = SR_S, .ram = {0x6000}};
    execute(&cpu, restore_post, &r);
    assert(!r.vector && r.a0 == (uint32_t)(uintptr_t)r.ram + 12);
    for (unsigned out=0;out<2;out++) {
        r=(struct result){.start_pc=0x4100};
        execute(&cpu,out ? packed_out : packed_in,&r);
        assert(r.vector==0x20dc && r.pc==0x4104 && r.ea==(uint32_t)(uintptr_t)r.ram);
    }
    r = (struct result){.sr = SR_S, .ram = {0x1234e007, 0x11223344, 0x55667788}};
    execute(&cpu, restore, &r);
    assert(!r.vector && r.pc == 2 && cpu.FPFrame == 0xe000 && !cpu.FPActive);
    r = run(save, 0, 0, SR_S);
    assert(r.ram[0] == 0x1234e007 && r.ram[1] == 0x11223344 && r.ram[2] == 0x55667788);
    assert(run(save, 0, 0, SR_S).ram[0] == 0x6000);
    r = (struct result){.sr = SR_S, .ram = {0x4100}};
    execute(&cpu, restore, &r);
    assert(r.vector == 56 && r.pc == 0 && cpu.FPFrame == 0x6000);
    r = (struct result){.sr = SR_S, .ram = {0}};
    execute(&cpu, restore, &r);
    assert(!r.vector && cpu.FPFrame == 0 && !cpu.FPActive);
    assert(run(save, 0, 0, SR_S).ram[0] == 0);
    check_null_stack();
    exception_roundtrips();
    translated_tests();
    /* MMULib 47.2 probe exit and Kickstart 46.143 context switch.
       Do not dereference the guest address on the host. A disabled
       FSAVE must leave A5 alone and report the would-be operand EA. */
    extern block write_pcr_d1, exec_save;
    assert(run(float_add, 0, 0, 0).fp0 == 3.75 && cpu.FPActive);
    r = run(write_pcr_d1, 0, 0x04300102, SR_S);
    assert(!r.vector && r.pc == 4 && cpu.PCR == (M060_PCR_RESET | 2) && !cpu.FPActive);
    r = (struct result){.sr = SR_S, .a5 = 0x08019546};
    execute(&cpu, exec_save, &r);
    assert(r.vector == 0x402c && r.pc == 2 && r.ea == 0x0801953a && r.a5 == 0x08019546);
    assert(cpu.FPFrame == 0x6000 && !cpu.FPActive);
    r = run(float_add, 0, 0, 0);
    assert(r.vector == 0x402c && r.pc == 4 && r.fp0 == 1.5);
    assert(run(fsin_reg, 0, 0, 0).vector == 0x402c);
    r = (struct result){0};
    execute(&cpu, fadd_mem, &r);
    assert(r.vector == 0x402c && r.ea == (uint32_t)(uintptr_t)r.ram);
    assert(!run(write_pcr_d1, 0, 0x04300100, SR_S).vector);
    assert(cpu.PCR == M060_PCR_RESET);
    assert(!run(save, 0, 0, SR_S).vector);
    execute(&cpu, fsin_disp, &r);
    assert(r.vector == 0x202c && r.ea == (uint32_t)(uintptr_t)r.ram + 12);
#endif
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
    delivery();
    check_vectors();
    compare_tracking();
#endif
    /* Same Darwin wrapper for both models, actual translated arithmetic
     * including precision and status handling. No guest dispatch or I/O. */
    extern block add_chain;
    for (int inexact = 0; inexact <= 1; ++inexact) {
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
        extern block add_eager;
        measure(add_eager, "Eager", inexact);
#endif
        measure(add_chain, "Translated", inexact);
    }
    puts("Native 68k sequences and 16384 seeded arithmetic and memory cases passed");
}
