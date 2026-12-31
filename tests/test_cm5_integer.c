// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <stdio.h>
#include "../machine/arm/cm5_integer.h"

static uint32_t frame[800*286];
int main(void)
{
    struct cm5_auto s={0};
    for (unsigned n=1;n<=16;n++)
        for (unsigned x=0;x<1920;x++)
            assert((x*cm5_step(n)>>16)==x/n);
    assert(cm5_factor(640,180,1920,1080)==3);
    assert(cm5_factor(640,180,1280,720)==2);
    assert(cm5_factor(640,256,1920,1080)==2);
    assert(cm5_factor(640,256,640,480)==0);
    for (int i=0;i<4;i++) cm5_window(&s,286,1,114,752,18,273);
    struct cm5_rect full={114,18,640,256}, wide={114,56,640,180};
    assert(cm5_same(s.window,full));
    for (int i=0;i<20;i++) assert(cm5_same(cm5_aperture(&s,frame,286,0),full));
    frame[800*56+114]=0xffabcdef;
    for (int i=0;i<7;i++) assert(cm5_same(cm5_aperture(&s,frame,286,0),full));
    assert(cm5_same(cm5_aperture(&s,frame,286,0),wide));
    frame[800*56+114]=0;
    assert(cm5_same(cm5_aperture(&s,frame,286,0),wide));
    assert(cm5_same(cm5_aperture(&s,frame,286,1),full));
    frame[800*273+753]=1;
    assert(cm5_same(cm5_aperture(&s,frame,286,0),full));
    for (int i=0;i<3;i++) cm5_window(&s,286,1,114,754,56,235);
    assert(cm5_same(s.window,full));
    cm5_window(&s,286,1,114,754,56,235);
    assert(cm5_same(s.window,wide));
    cm5_window(&s,286,0,-1,801,-1,280);
    assert(cm5_same(s.window,wide));
    puts("Auto integer modes, fades, border detail and exact pixel repeats passed");
}
