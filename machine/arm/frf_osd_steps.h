/* FRF standalone AGA OSD: portable menu value stepping.
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef FRF_OSD_STEPS_H
#define FRF_OSD_STEPS_H

/* One game's five WHDLoad save-state slots. */
static inline int frf_osd_slot_step(int current,int dir)
{
    if(current<1 || current>5) current=1;
    int n=current+dir;
    if(n<1)return 5;
    if(n>5)return 1;
    return n;
}

/* Volume: -1 mute, 0..4 = 100, 150, 200, 300, 400 % (as stored since the
   first versions), and from v1.36 -10..-2 = 10..90 % in steps of ten. The
   menu walks them in order of loudness: mute, 10 ... 90, 100, 150 ... 400. */
static inline int frf_osd_volume_pc(int v)
{
    static const int t[5]={100,150,200,300,400};
    if(v>=0)return t[v<5?v:2];
    if(v<=-2&&v>=-10)return (v+11)*10;
    return 0;
}
static inline int frf_osd_volume_step(int current,int dir)
{
    /* place in the order of loudness: 0 mute, 1..9 = 10..90 %, 10..14 = 100..400 % */
    int pos=current>=0?10+(current>4?4:current):current==-1?0:current>=-10?current+11:0;
    pos+=dir>0?1:dir<0?-1:0;
    if(pos<0)pos=0;
    if(pos>14)pos=14;
    return pos>=10?pos-10:pos==0?-1:pos-11;
}
#endif
