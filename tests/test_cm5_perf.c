#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "../machine/Emu68/src/cm5_jit.h"
#include "../machine/arm/cm5_scale.h"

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
                assert(cm5_mask(word) == (((64-2*w+len)<<16) | r));
            }
    assert(n == 1302 && !cm5_mask(0) && !cm5_mask(UINT32_MAX));
    qsort(valid,n,sizeof *valid,order);
    uint32_t x = 1;
    for (unsigned i = 0; i < 200000; ++i) {
        x = x*1664525u + 1013904223u;
        assert(!!cm5_mask(x) == !!bsearch(&x,valid,n,sizeof *valid,order));
    }
}

static void test_chip_code(void)
{
    /* An absolute write can patch a later immediate, or an earlier
       operand that a backwards branch is about to revisit. */
    assert(cm5_chip_patch(0x1000, 0x1012));
    assert(cm5_chip_patch(0x1012, 0x1000));
    assert(cm5_chip_patch(0, 0x1fffff));
    assert(cm5_chip_code(0x1ffffe));
    assert(!cm5_chip_code(0x200000));
    assert(!cm5_chip_patch(0x1000, 0x200000));
    assert(!cm5_chip_patch(0x1000, 0xdff058));
    assert(!cm5_chip_patch(0x1000, 0xffff8000));
    assert(!cm5_chip_patch(0xf80000, 0x1000));
    assert(!cm5_chip_patch(0x40000000, 0x1012));
}

static void test_epoch(void)
{
    const uint32_t rom = 0xf80000;
    assert(cm5_promote(rom, rom, rom+2, 7, 7, 6, 1));
    assert(cm5_promote(0xfffffe, rom, 0x1000000, 7, 7, 6, 1));
    assert(!cm5_promote(rom, rom-2, rom+2, 7, 7, 6, 1));
    assert(!cm5_promote(rom, rom, 0x1000002, 7, 7, 6, 1));
    assert(!cm5_promote(rom, rom, rom, 7, 7, 6, 1));
    assert(!cm5_promote(rom, rom, rom+2, 7, 7, 6, 0));
    assert(!cm5_promote(rom, rom, rom+2, 7, 6, 6, 1));
    assert(!cm5_promote(rom, rom, rom+2, 7, 7, 5, 1));
    assert(!cm5_promote(rom, rom, rom+2, 0, 0, UINT32_MAX, 1));
    for (uint32_t pc = 0; pc < 0x2000000; pc += 2)
        if (pc < rom || pc >= 0x1000000)
            assert(!cm5_promote(pc, pc, pc+2, 7, 7, 6, 1));
}

static void branch(uint32_t delta)
{
    uint32_t words[2], pc = 0xfffff800;
    unsigned count = cm5_pc_delta(words, 18, delta);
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

enum { STRIDE = 673, PITCH = 1301, ROWS = 720 };
static uint32_t src[STRIDE * 370], ref[PITCH * (ROWS+2)], out[PITCH * (ROWS+2)];
static volatile uint32_t checksum;
static __attribute__((noinline)) void render(unsigned w, unsigned h, unsigned dx, unsigned dy, int fast)
{
    uint32_t *start = src + STRIDE * 3 + 7;
    uint32_t *dest = (fast ? out : ref) + PITCH + 3;
    if (fast) {
        cm5_scale((uint8_t *)dest, PITCH*4, (const uint8_t *)start, STRIDE*4, w,h,dx,dy);
    } else {
        for (unsigned y=0, sy=0; y<h; ++y, sy+=dy)
            for (unsigned x=0, sx=0; x<w; ++x, sx+=dx)
                dest[y*PITCH+x] = start[(sy>>16)*STRIDE+(sx>>16)];
    }
    checksum ^= dest[(h-1)*PITCH+w-1];
}

static void compare(unsigned sw, unsigned sh, unsigned w, unsigned h, int bench)
{
    unsigned dx = (sw<<16)/w, dy = (sh<<16)/h;
    memset(ref, 0xa5, sizeof ref);
    memset(out, 0xa5, sizeof out);
    for (int fast = 0; fast <= 1; fast++) {
        render(w,h,dx,dy,fast);
        if (bench) {
            clock_t t = clock();
            for (int i=0; i<60; ++i) render(w,h,dx,dy,fast);
            printf("%ux%u -> %ux%u %s %.1f host CPU us/frame\n", sw,sh,w,h,
                   fast ? "candidate" : "reference", (clock()-t)*1e6/CLOCKS_PER_SEC/60);
        }
    }
    assert(!memcmp(ref, out, sizeof out));
}

int main(void)
{
    test_masks();
    test_chip_code();
    test_epoch();
    for (uint32_t i=0; i<=0x1000000; ++i) { branch(i); branch(0u-i); }
    branch(0x80000000);
    for (unsigned i=0; i<sizeof src/sizeof *src; ++i) src[i] = i*2654435761u;
    for (unsigned w=1; w<=19; ++w) {
        compare(w,5,w,5,0);
        compare(w,5,2*w,10,0);
    }
    compare(640,360,317,199,0);
    compare(640,360,640,360,1);
    compare(640,360,1280,720,1);
    compare(640,256,1193,719,1);
    puts("CM5 revalidation, logical masks, PC deltas and framebuffer comparisons passed");
}
