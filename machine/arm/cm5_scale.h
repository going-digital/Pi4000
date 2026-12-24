#pragma once
#include <stdint.h>
#if defined(__ARM_NEON) && !defined(CM5_SCALAR)
#include <arm_neon.h>
#endif

/* Source and destination are disjoint. Preserve the original truncated
   16.16 mapping for every ratio, including non-integral zoom. */
static inline void cm5_row(uint32_t *restrict dst, const uint32_t *restrict src,
                           uint32_t width, uint32_t step)
{
    uint32_t x = 0;
#if defined(__ARM_NEON) && !defined(CM5_SCALAR)
    if (step == 65536) {
        for (; x + 4 <= width; x += 4)
            vst1q_u32(dst + x, vld1q_u32(src + x));
    } else if (step == 32768) {
        for (; x + 8 <= width; x += 8) {
            uint32x4_t pixels = vld1q_u32(src + x / 2);
            uint32x4x2_t pair = {{pixels, pixels}};
            vst2q_u32(dst + x, pair);
        }
    }
#endif
    for (uint32_t sx = x * step; x < width; ++x, sx += step)
        dst[x] = src[sx >> 16];
}

static inline void cm5_scale(uint8_t *dst, uint32_t pitch, const uint8_t *src,
                             uint32_t stride, uint32_t w, uint32_t h,
                             uint32_t dx, uint32_t dy)
{
    uint32_t sy = 0;
    for (uint32_t y = 0; y < h; ++y, sy += dy) {
        uint8_t *row = dst + y * pitch;
        if (y && (sy >> 16) == ((sy - dy) >> 16))
            cm5_row((uint32_t *)row, (const uint32_t *)(row - pitch), w, 65536);
        else
            cm5_row((uint32_t *)row, (const uint32_t *)(src + (sy >> 16) * stride), w, dx);
    }
}
