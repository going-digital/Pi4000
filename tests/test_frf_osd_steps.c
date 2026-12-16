/* Portable RC9 menu steps regression.
 * SPDX-License-Identifier: GPL-2.0-only
 * cc -std=c11 -Wall -Wextra -Werror tests/test_frf_osd_steps.c -o /tmp/frf_osd_test && /tmp/frf_osd_test
 */
#include <stdio.h>
#include "../machine/arm/frf_osd_steps.h"
int main(void)
{
    for (int n=1;n<=5;n++) {
        int right=frf_osd_slot_step(n,1),left=frf_osd_slot_step(n,-1);
        if (right!=(n==5?1:n+1)||left!=(n==1?5:n-1)) return n;
    }
    /* volume: mute, 10..90 %, 100, 150, 200, 300, 400 % - up and down through all of them */
    static const int pc[15]={0,10,20,30,40,50,60,70,80,90,100,150,200,300,400};
    if(frf_osd_volume_step(-1,-1)!=-1)return 10;
    if(frf_osd_volume_step(4,1)!=4)return 11;
    int v=-1;
    for(int n=0;n<15;n++){
        if(frf_osd_volume_pc(v)!=pc[n])return 20+n;
        int up=frf_osd_volume_step(v,1);
        if(n<14&&frf_osd_volume_step(up,-1)!=v)return 40+n;
        v=up;
    }
    /* the values stored by older versions keep their meaning */
    if(frf_osd_volume_pc(0)!=100||frf_osd_volume_pc(2)!=200||frf_osd_volume_pc(-1)!=0)return 60;
    if(frf_osd_volume_step(0,-1)!=-2||frf_osd_volume_pc(-2)!=90)return 61;
    if(frf_osd_volume_step(-1,1)!=-10||frf_osd_volume_pc(-10)!=10)return 62;
    puts("PASS: WHDLoad save-slot menu and volume steps");
    return 0;
}
