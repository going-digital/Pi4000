#pragma once
#include <stdint.h>

/* The low 2 MiB are the Amiga Chip RAM aperture. Keep this predicate
   stable through ROM overlay changes so a quick-lookup entry cannot
   outlive a translation discarded by the checked dispatcher. */
static inline int cm5_chip_code(uint32_t pc)
{
    return pc < 0x200000u;
}

static inline int cm5_chip_patch(uint32_t pc, uint32_t destination)
{
    return cm5_chip_code(pc) && cm5_chip_code(destination);
}

static inline int cm5_rom_span(uint32_t pc, uint32_t lo, uint32_t hi)
{
    return lo >= 0xf80000u && lo <= pc && pc < hi && hi <= 0x1000000u;
}

static inline int cm5_promote(uint32_t pc, uint32_t lo, uint32_t hi,
                              uint32_t epoch, uint32_t frame, uint32_t previous,
                              int same_controls)
{
    return epoch && epoch == frame && previous == epoch - 1 &&
           same_controls && cm5_rom_span(pc, lo, hi);
}

/* W-register ADD/SUB (immediate), S=0. Return zero for the existing
   materialise-and-add path. Unsigned arithmetic also covers INT32_MIN. */
static inline unsigned cm5_pc_delta(uint32_t words[2], unsigned reg, uint32_t delta)
{
    unsigned neg = delta >> 31;
    uint32_t mag = neg ? 0u - delta : delta;
    if (!mag || mag > 0xffffffu) return 0;
    uint32_t base = 0x11000000u | (neg << 30) | (reg << 5) | reg;
    unsigned n = 0;
    if (mag >> 12) words[n++] = base | (1u << 22) | ((mag >> 12) << 10);
    if (mag & 4095) words[n++] = base | ((mag & 4095) << 10);
    return n;
}

/* A logical immediate repeats one circular run of ones per element.
   The distance between the first two rising edges gives the only
   possible element width. Emu68 packs the actual run length, not length-1. */
static inline uint32_t cm5_mask(uint32_t value)
{
    uint32_t edges = value & ~((value << 1) | (value >> 31));
    if (!edges) return 0;
    unsigned start = __builtin_ctz(edges);
    edges &= edges - 1;
    unsigned width = 32;
    if (edges) {
        width = (unsigned)__builtin_ctz(edges) - start;
        if (width & (width - 1)) return 0;
        if (((value >> width) | (value << (32 - width))) != value) return 0;
    }
    uint32_t run = (value >> start) | (value << ((32 - start) & 31));
    unsigned ones = __builtin_ctz(~run);
    return ((((-2u * width) & 63u) | ones) << 16) | ((0u - start) & (width - 1));
}
