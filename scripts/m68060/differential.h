/* SPDX-License-Identifier: MPL-2.0 */
#if defined(CM5_68060) && !defined(CM5_FAST_FP)
#include <inttypes.h>
#define OP(name, kind, ...) extern block name;
#include "diff_ops.h"
#undef OP
static int differential(void)
{
    enum { REG, MEM, FP };
    static const struct { block *fn; unsigned kind, size; } ops[] = {
#define OP(name, kind, ...) {name, kind, sizeof((uint16_t[]){__VA_ARGS__})},
#include "diff_ops.h"
#undef OP
    };
    unsigned id, value, ccr;
    uint64_t x, y;
    int n;
    while ((n = scanf("%x%x%x%" SCNx64 "%" SCNx64, &id, &value, &ccr, &x, &y)) != EOF) {
        if (n != 5 || id >= sizeof(ops)/sizeof(*ops)) return 2;
        struct result r = {.d0 = value, .sr = swap_cv(ccr),
                           .ram = {~value, value ^ 0x80000000u, ~value}};
        __builtin_memcpy(&r.fp0, &x, 8);
        __builtin_memcpy(&r.fp1, &y, 8);
        execute(&cpu, ops[id].fn, &r);
        assert(!r.vector && r.pc == ops[id].size);
        if (ops[id].kind == FP) {
            uint64_t result;
            __builtin_memcpy(&result, &r.fp0, 8);
            printf("%" PRIx64 " %x\n", result, r.fpsr);
        } else if (ops[id].kind == MEM) {
            assert(r.ram[0] == ~value && r.ram[1] == (value ^ 0x80000000u));
            printf("%x %x %x\n", r.d0, swap_cv(r.sr), r.a0 - guest(r.ram));
        } else {
            printf("%x %x\n", r.d0, swap_cv(r.sr));
        }
    }
    return ferror(stdin);
}
#endif
