/* SPDX-License-Identifier: MPL-2.0
 * Apple Silicon, cached host memory. No framebuffer device required. */
#include <stdio.h>
#include <stdint.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "aga/chipset.h"
struct screen { uint8_t *base; unsigned w,h,pitch,bpp,red,blue; };
#include "linux-view.h"
#include "linux-display-test.h"

int main(void)
{
    display_test();
    static uint32_t src[AGA_OUT_W*AGA_OUT_H],dst[1280*720];
    struct screen s={(uint8_t *)dst,1280,720,5120,4,16,0};
    for(int trial=0;trial<3;trial++) for(int fast=0;fast<=1;fast++) {
        uint64_t start=clock_gettime_nsec_np(CLOCK_MONOTONIC);
        for(int i=0;i<200;i++) {
            src[i]=i;
            draw(s,src,0,fast);
        }
        printf("neon=%d %.3f ms %x\n",fast,
               (clock_gettime_nsec_np(CLOCK_MONOTONIC)-start)/2e8,dst[200]);
    }
}
