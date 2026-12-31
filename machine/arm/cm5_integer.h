// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>
#include "aga_crop.h"

/* Horizontal units are hires samples. One square lores pixel is two
 * samples wide and one progressive row tall. */
struct cm5_rect { unsigned x,y,w,h; };
struct cm5_auto {
    struct cm5_rect window, pending;
    unsigned repeats, bars, wide;
};

static inline int cm5_same(struct cm5_rect a, struct cm5_rect b)
{
    return a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h;
}

static inline void cm5_window(struct cm5_auto *s, int rows, int ok,
                              int left, int right, int top, int bottom)
{
    if (!ok || left<0 || right>CROP_FRAME_W || top<0 || bottom>=rows ||
        right-left<160 || bottom-top<63) { s->repeats=0; return; }
    int x,w;
    crop_auto_span(left & ~1,(right+1)&~1,&x,&w);
    struct cm5_rect r={x,top,w,bottom-top+1};
    if (!cm5_same(r,s->pending)) { s->pending=r; s->repeats=0; }
    if (s->repeats<4) s->repeats++;
    if (s->repeats==4 && !cm5_same(r,s->window)) {
        s->window=r;
        s->wide=s->bars=0;
    }
}

/* Some programs leave DIW at full height and letterbox the picture.
 * Only test a fixed centred 16:9 aperture. Never zoom to a moving object.
 * Require visible content before switching in, retain across black fades,
 * and immediately restore the tall view when either bar contains detail. */
static inline struct cm5_rect cm5_aperture(struct cm5_auto *s,const uint32_t *frame,
                                            unsigned rows,int woven)
{
    struct cm5_rect r=s->window;
    if (!r.w || r.y+r.h>rows) r=(struct cm5_rect){114,18,640,rows==237?200:256};
    unsigned wide_h=(r.w*9+16)/32;
    if (woven || r.h<wide_h+8) return r;
    unsigned pad=(r.h-wide_h)/2;
    const uint32_t *base=frame+r.y*CROP_FRAME_W+r.x;
    for (unsigned i=0;i<r.h-wide_h;i++) {
        const uint32_t *p=base+(i<pad?i:i+wide_h)*CROP_FRAME_W;
        for (unsigned x=0;x<r.w;x++) if (p[x]&0xffffffu) {
            s->bars=s->wide=0;
            return r;
        }
    }
    if (!s->wide) {
        unsigned any=0;
        for (unsigned y=pad;y<pad+wide_h && !any;y+=4)
            for (unsigned x=0;x<r.w;x+=4) any|=base[y*CROP_FRAME_W+x]&0xffffffu;
        if (!any || ++s->bars<8) return r;
        s->wide=1;
    }
    r.y+=pad; r.h=wide_h;
    return r;
}

/* Ceil the fixed point reciprocal. For output widths up to 1920 and
 * multipliers up to 16, accumulated error stays below a source sample
 * boundary, including the last pixel of every repeated group. */
static inline unsigned cm5_step(unsigned n) { return (65536u+n-1)/n; }
static inline unsigned cm5_factor(unsigned w,unsigned h,unsigned aw,unsigned ah)
{
    unsigned nx=aw/w, ny=ah/(2*h);
    return nx<ny ? nx : ny;
}
