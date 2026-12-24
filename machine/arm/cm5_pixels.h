/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#define CM5_LINE_MAX 1920u

/* The AGA core writes native 0xAARRGGBB words. Firmware scans little-endian
 * pixels. Drop guest alpha so a transparent border cannot expose the splash. */
static inline uint32_t cm5_pixel(uint32_t v, int swap_rb)
{
    if (swap_rb)
        v = ((v & 255u) << 16) | (v & 0xff00u) | ((v >> 16) & 255u);
    return v | 0xff000000u;
}

static inline uint16_t cm5_565(uint32_t v)
{
    return (uint16_t)(((v >> 8) & 0xf800u) | ((v >> 5) & 0x07e0u) | ((v >> 3) & 31u));
}

static inline int cm5_valid_fb(uint32_t base, uint32_t size, uint32_t pitch,
                               uint32_t w, uint32_t h, uint32_t depth)
{
    return (depth == 16 || depth == 32) && base && !(base & 3u) &&
           w && w <= CM5_LINE_MAX && h && h <= 1080 && !(pitch & 3u) &&
           pitch >= w * (depth/8) && pitch <= size/h &&
           (uint64_t)base + size <= 0x40000000ULL;
}

static inline void cm5_copy_row(void *dst, const uint32_t *src, uint32_t width,
                                uint32_t step, uint32_t depth, int swap_rb)
{
    uint32_t sx=0;
    if (depth == 16) {
        uint16_t *d=dst;
        for (uint32_t x=0; x<width; ++x,sx+=step) {
            uint16_t v=cm5_565(cm5_pixel(src[sx>>16],swap_rb));
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            v=__builtin_bswap16(v);
#endif
            d[x]=v;
        }
    } else {
        uint32_t *d=dst;
        for (uint32_t x=0; x<width; ++x,sx+=step) {
            uint32_t v=cm5_pixel(src[sx>>16],swap_rb);
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            v=__builtin_bswap32(v);
#endif
            d[x]=v;
        }
    }
}

/* Cache the converted line in CPU RAM. Reading it back from the uncached
 * display for duplicate output rows would be considerably more expensive. */
#ifdef CM5_VIDEO
#include "cm5_scale.h"
#endif
union cm5_line {
    uint16_t rgb16[CM5_LINE_MAX];
    uint32_t rgb32[CM5_LINE_MAX];
};

static inline void cm5_show_rows(uint8_t *dst, uint32_t pitch, const uint8_t *src,
                                 uint32_t stride, uint32_t w, uint32_t h,
                                 uint32_t dx, uint32_t dy, unsigned depth,
                                 int swap_rb, union cm5_line *line)
{
    if (w > CM5_LINE_MAX) return;
    for (uint32_t y=0,sy=0; y<h; ++y,sy+=dy) {
        if (!y || (sy>>16)!=((sy-dy)>>16)) {
            const uint32_t *row=(const uint32_t *)(src+(sy>>16)*stride);
            cm5_copy_row(line,row,w,dx,depth,swap_rb);
        }
        uint8_t *to=dst+y*pitch;
        if (depth==16) {
            uint16_t *d=(uint16_t *)to;
            unsigned x=0;
#if defined(CM5_VIDEO) && defined(__ARM_NEON) && !defined(CM5_SCALAR)
            for (;x+8<=w;x+=8) vst1q_u16(d+x,vld1q_u16(line->rgb16+x));
#endif
            for (;x<w;x++) d[x]=line->rgb16[x];
        } else {
#ifdef CM5_VIDEO
            cm5_row((uint32_t *)to,line->rgb32,w,65536);
#else
            for (unsigned x=0;x<w;x++) ((uint32_t *)to)[x]=line->rgb32[x];
#endif
        }
    }
}
