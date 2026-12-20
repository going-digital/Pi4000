#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../machine/Emu68/src/cm4_jit.h"

/* Construct every legal immediate independently, then check random words
   against a sorted set of these encodable values. */
#include <stdlib.h>
static int order(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}
static void test_masks(void)
{
    uint32_t valid[1302], n = 0;
    for (unsigned w = 2; w <= 32; w *= 2)
        for (unsigned len = 1; len < w; len++)
            for (unsigned r = 0; r < w; r++) {
                uint32_t word = 0;
                for (unsigned b = 0; b < 32; b++)
                    if ((b+r)%w < len) word |= 1u << b;
                valid[n++] = word;
                assert(cm4_mask(word) == (((64-2*w+len)<<16) | r));
            }
    assert(n == 1302 && !cm4_mask(0) && !cm4_mask(UINT32_MAX));
    qsort(valid,n,sizeof *valid,order);
    uint32_t x = 1;
    for (unsigned i = 0; i < 200000; ++i) {
        x = x*1664525u + 1013904223u;
        assert(!!cm4_mask(x) == !!bsearch(&x,valid,n,sizeof *valid,order));
    }
}

static void test_epoch(void)
{
    const uint32_t rom = 0xf80000;
    assert(cm4_promote(rom, rom, rom+2, 7, 7, 6, 1));
    assert(cm4_promote(0xfffffe, rom, 0x1000000, 7, 7, 6, 1));
    assert(!cm4_promote(rom, rom-2, rom+2, 7, 7, 6, 1));
    assert(!cm4_promote(rom, rom, 0x1000002, 7, 7, 6, 1));
    assert(!cm4_promote(rom, rom, rom, 7, 7, 6, 1));
    assert(!cm4_promote(rom, rom, rom+2, 7, 7, 6, 0));
    assert(!cm4_promote(rom, rom, rom+2, 7, 6, 6, 1));
    assert(!cm4_promote(rom, rom, rom+2, 7, 7, 5, 1));
    assert(!cm4_promote(rom, rom, rom+2, 0, 0, UINT32_MAX, 1));
    for (uint32_t pc = 0; pc < 0x2000000; pc += 2)
        if (pc < rom || pc >= 0x1000000)
            assert(!cm4_promote(pc, pc, pc+2, 7, 7, 6, 1));
}

static void branch(uint32_t delta)
{
    uint32_t words[2], pc = 0xfffff800;
    unsigned count = cm4_pc_delta(words, 18, delta);
    if (delta == 0 || (delta > 0xffffff && delta < 0xff000001)) {
        assert(!count);
        return;
    }
    assert(count && count <= 2);
    if (!(delta & 4095)) assert(count == 1);
    for (unsigned i = 0; i < count; i++) {
        uint32_t op = words[i];
        /* 32-bit, no flag update, source and destination W18. */
        assert((op & 0xbF8003ffu) == 0x11000252u);
        uint32_t imm = ((op >> 10) & 4095) << ((op & 0x400000) ? 12 : 0);
        pc += op & 0x40000000 ? 0u - imm : imm;
    }
    assert(pc == 0xfffff800u + delta);
}

int main(void)
{
    test_masks();
    test_epoch();
    for (uint32_t i=0; i<=0x1000000; ++i) { branch(i); branch(0u-i); }
    branch(0x80000000);
    puts("CM4 revalidation, logical masks and PC deltas passed");
}
