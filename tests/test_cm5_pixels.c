#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../machine/arm/cm5_pixels.h"

static union cm5_line line;
static uint32_t source[16][31];
static uint8_t image[40][8192] __attribute__((aligned(64)));

static void render(unsigned bits, unsigned w, int swap)
{
    unsigned bytes=bits/8, dx=(29u<<16)/w, dy=(15u<<16)/37;
    memset(image,0xa5,sizeof image);
    cm5_show_rows(&image[1][bytes],sizeof image[0],(uint8_t *)source,
                  sizeof source[0],w,37,dx,dy,bits,swap,&line);
    for (unsigned y=0;y<40;y++) {
        for (unsigned i=0;i<sizeof image[0];i++) {
            if (!y || y>37 || i<bytes || i>=(w+1)*bytes) {
                assert(image[y][i]==0xa5);
                continue;
            }
            unsigned x=i/bytes-1;
            uint32_t v=source[((y-1)*dy)>>16][(x*dx)>>16];
            unsigned r=(v>>(swap?0:16))&255, g=(v>>8)&255, b=(v>>(swap?16:0))&255;
            unsigned expected=bits==32 ? 0xff000000u+(r<<16)+(g<<8)+b
                                       : (r/8)*2048+(g/4)*32+b/8;
            assert(image[y][i]==((expected>>(8*(i%bytes)))&255));
        }
    }
}
int main(void)
{
    assert(cm5_valid_fb(0x3f800000,4147200,3840,1920,1080,16));
    assert(!cm5_valid_fb(0x3f800000,4147200,3840,1920,1080,32));
    assert(!cm5_valid_fb(0x3f800000,4147200,3840,1280,720,32));
    assert(cm5_valid_fb(0x3f800000,3686400,5120,1280,720,32));
    assert(!cm5_valid_fb(0x3f800000,4147199,3840,1920,1080,16));
    assert(!cm5_valid_fb(0x3ffff000,4147200,3840,1920,1080,16));
    assert(!cm5_valid_fb(0,4147200,3840,1920,1080,16));
    assert(!cm5_valid_fb(4096,4147200,3840,1920,0,16));
    for (unsigned y=0;y<16;y++)
        for (unsigned x=0;x<31;x++) source[y][x]=(x+y*31)*2654435761u;
    for (unsigned bits=16;bits<=32;bits+=16)
        for (int swap=0;swap<2;swap++) {
            for (unsigned w=1;w<=32;w++) render(bits,w,swap);
            render(bits,1571,swap);
            render(bits,1920,swap);
        }
    puts("CM5 scanout bounds, RGB565, 32-bit colour and row duplication passed");
}
