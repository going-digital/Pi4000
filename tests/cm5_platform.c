// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "../machine/arm/cm5_fan.h"
#include "../machine/arm/cm5_scale_probe.h"

/* Exercise actual SQ/CQ wrap and sector conversion against RAM only. */
static uint32_t pool[6*1024];
static uint8_t media[128*4096],expected[sizeof media];
static unsigned fault, commands;
static uint64_t tick;
static uintptr_t aga_chip_base;
static unsigned aga_chip_size;
#define AGA_FB_RESERVE 0
#define BM_XHCI_DMA_SIZE 0
static uint64_t hz(void){ return 1000; }
static uint64_t now(void){ return tick++; }
static void udelay(unsigned t){ tick+=t; }
static uint64_t dma_addr(const volatile void *p){ return (uintptr_t)p; }
static unsigned get(const volatile uint32_t *p){return *p;}
static void put(volatile uint32_t *p,unsigned v){*p=v;}
static unsigned rd(uintptr_t a){(void)a;return 0;}
static void wr(uintptr_t,unsigned);
static void bridge_update(unsigned a,unsigned b,unsigned c,unsigned d){(void)a;(void)b;(void)c;(void)d;}
static int bridge_link(unsigned a){(void)a;return 0;}
static int bridge_train(unsigned a,unsigned b){(void)a;(void)b;return -1;}
#include "../machine/arm/cm5_nvme.inc"

static void wr(uintptr_t addr,unsigned tail)
{
    if (addr!=NV_BAR+4104 || fault==1) return;
    struct nv_queue *q=nv.queue+1;
    uint32_t *cmd=pool+2048+16*((tail+15)%16), *cq=pool+3072+4*q->cq;
    uint8_t *p=media+(cmd[10]<<nv.shift);
    unsigned size=((cmd[12]&65535)+1)<<nv.shift;
    assert(cmd[11]==0 && size<=4096 && cmd[1]==1);
    assert((cmd[6]|((uint64_t)cmd[7]<<32))==(uintptr_t)(pool+4096));
    if ((cmd[0]&255)==1) {
        assert(cmd[12]&(1u<<30));
        memcpy(p,pool+4096,size);
    } else {
        assert((cmd[0]&255)==2);
        memcpy(pool+4096,p,size);
    }
    cq[2]=1u<<16;
    cq[3]=(q->phase<<16)|(cmd[0]>>16);
    if (fault==2) cq[3]^=1;
    commands++;
}

static void disk(unsigned shift)
{
    memset(&nv,0,sizeof nv);
    memset(pool,0,sizeof pool);
    nv.mem=pool; nv.ready=1; nv.ns=1; nv.stride=4; nv.shift=shift;
    nv.blocks=sizeof media>>shift; nv.queue[1].phase=1;
    memset(media,0xbd,sizeof media);
    memset(media,0,512);
    media[510]=0x55; media[511]=0xaa; media[450]=0xda;
    media[454]=8; media[458]=80;
    uint64_t base; uint32_t size;
    assert(!cm5_disk_partition(1,&base,&size));
    assert(base==(8u<<(shift-9)) && size==(80u<<(shift-9)));
    assert(cm5_disk_partition(0,&base,&size));
    media[466]=0x83; media[470]=12; media[474]=16;
    assert(cm5_disk_partition(1,&base,&size));
    media[466]=0;
    memcpy(expected,media,sizeof media);
    uint8_t buf[13*512];
    for(unsigned i=1;i<60;i++) {
        memset(buf,i,sizeof buf);
#ifdef CM5_NVME_WRITES
        assert(!cm5_disk_io(i,13,buf,1));
        memcpy(expected+i*512,buf,sizeof buf);
#else
        assert(cm5_disk_io(i,13,buf,1)==-3);
#endif
        memset(buf,0,sizeof buf);
        assert(!cm5_disk_io(i,13,buf,0));
        assert(!memcmp(buf,expected+i*512,sizeof buf));
        assert(!memcmp(media,expected,sizeof media));
    }
    unsigned prev=commands;
    assert(cm5_disk_io(1023,2,buf,0) && cm5_disk_io(UINT64_MAX,1,buf,0));
    assert(prev==commands);
    fault=shift==9?1:2;
    assert(cm5_disk_io(1,1,buf,0) && !nv.ready);
    fault=0;
}

int main(void)
{
    nv_init(); assert(nv.stage==1 && !nv.ready);
    disk(9); disk(12);
    assert(cm5_fan_duty(0,45,0)==100 && cm5_fan_duty(30000,45,1)==100);
    assert(cm5_fan_duty(40000,100,0)==45 && cm5_fan_duty(45000,45,0)==60);
    assert(cm5_fan_duty(43000,60,0)==60 && cm5_fan_duty(55000,60,0)==80);
    assert(cm5_fan_duty(65000,80,0)==100);
    assert(cm5_fan_duty(63000,100,0)==100 && cm5_fan_duty(61000,100,0)==80);
    for (unsigned bits=16;bits<=32;bits+=16)
        assert(cm5_scale_probe(1280,720,bits) && cm5_scale_probe(1920,1080,bits));
    printf("%u RAM-backed NVMe commands, cooling curve and pixel checks passed\n",commands);
}
