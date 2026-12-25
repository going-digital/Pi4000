// SPDX-License-Identifier: MPL-2.0
// Synthetic boot containers only. Never linked into the production executable.
#define main image_main
#include "image.c"
#undef main
#include <assert.h>
static int calls,mode;
static void put(unsigned char *b,int offset,uint32_t n) { memcpy(b+offset,&n,4); }
static int mock(int fd,int stage,void *dst,unsigned size)
{
    assert(fd==-1);
    unsigned char *p=dst;
    calls++;
    if(mode==1) return -1;
    memset(p,0,size);
    if(mode==2) return 0;
    unsigned offset=stage?20:12;
    if(stage) {
        put(p,16,0x89119800);
        put(p,36,mode==3?BOOT_MAX+4:65536);
    } else {
        memcpy(p+4,"eGON.BT0",8);
        put(p,16,HEADER_READ);
    }
    unsigned sum=0x5f0a6c39;
    for(unsigned i=0;i<HEADER_READ;i+=4) sum+=word(p+i);
    put(p,offset,sum+(mode==4));
    if(mode==5 && calls==2) p[500]=1;
    return 0;
}
int main(void)
{
    sums=output("Boot.sha256");
    for(mode=1;mode<=5;mode++) {
        calls=0;
        assert(capture(-1,1,mock)==0);
        assert(access("Boot1.bin",F_OK)!=0);
    }
    mode=0;
    assert(capture(-1,0,mock)==1);
    assert(capture(-1,1,mock)==1);
    finish(sums);
    puts("Synthetic boot cases PASS");
}
