// SPDX-License-Identifier: MIT
#pragma once
#include "cm5_pixels.h"
/* Exercise the production scaler without an HDMI sink. Sweep a complete
   scanout a strip at a time using a repeating source tile. */
static inline unsigned cm5_scale_probe(unsigned w, unsigned h, unsigned depth)
{
    static uint32_t src[8][800], out[16][1922];
    static union cm5_line line;
    const unsigned pitch=sizeof out[0], b=depth/8, dx=(800u<<16)/w;
    for (unsigned i=0;i<8;i++)
        for (unsigned j=0;j<800;j++) src[i][j]=(i*800+j)*2654435761u;
    for (unsigned y=0;y<h;y+=16) {
        unsigned rows=h-y<16?h-y:16, swap=(y>>4)&1;
        memset(out,0xa5,sizeof out);
        cm5_show_rows((uint8_t *)out+4,pitch,(const uint8_t *)src,sizeof src[0],
                      w,rows,dx,32768,depth,swap,&line);
        for (unsigned i=0;i<rows;i++) {
            const uint8_t *p=(uint8_t *)out[i]+4;
            if (out[i][0]!=0xa5a5a5a5 || out[i][1+w*b/4]!=0xa5a5a5a5) return 0;
            for (unsigned x=0;x<w;x++) {
                unsigned s=src[i/2][(x*dx)>>16];
                unsigned r=(s>>(swap?0:16))&255, g=(s>>8)&255, bl=(s>>(swap?16:0))&255;
                unsigned expected=depth==16 ? (r/8)*2048+(g/4)*32+bl/8 :
                    0xff000000u+(r<<16)+(g<<8)+bl;
                for (unsigned j=0;j<b;j++) if (p[x*b+j]!=((expected>>(8*j))&255)) return 0;
            }
        }
    }
    return 1;
}
