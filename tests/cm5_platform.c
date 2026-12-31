// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "../machine/arm/cm5_fan.h"
#include "../machine/arm/cm5_scale_probe.h"

/* Exercise actual SQ/CQ wrap and sector conversion against RAM only. */
static uint32_t pool[6*1024];
#ifdef CM5_NVME_CHECK
static uint8_t media[10000*512];
#else
static uint8_t media[128*4096],expected[sizeof media];
#endif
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

#ifdef BM_FAT_HOST_TEST
#include "../machine/arm/bm_hd.h"
void *tlsf;
uint32_t bm_rtc_dos(void){ return 0; }
uintptr_t vid_base;
uint32_t vid_memory;
extern volatile struct bmhd_shared *bm_hd_test_page(void);

static int request(volatile struct bmhd_shared *p, unsigned cmd, unsigned lba)
{
    p->unit=0; p->cmd=cmd; p->lba=lba; p->count=2;
    p->seq++;
    p->state=BMHD_REQ;
    bm_hd_service();
    assert(p->completed==p->seq);
    return (int32_t)p->result;
}

static void guest(unsigned shift)
{
    bm_hd_boot("hardfile2=rw,DH2:nvme0p1,32,1,2,512,-128,,uae2\n"
               "hardfile2=rw,DH3:nvme0p1,32,1,2,512,-128,,uae3\n"
               "hardfile2=rw,DH4:nvme0p2,32,1,2,512,-128,,uae4\n");
    bm_hd_map(0,0);
    volatile struct bmhd_shared *p=bm_hd_test_page();
    unsigned blocks=80u<<(shift-9),offset=(8u<<shift)+7*512;
    assert(p && p->units==1 && p->unit_info[0].blocks==blocks);
    assert(!strcmp(bm_hd_unit_file(0),"nvme0p1"));
    assert(request(p,BMHD_READ,7)==2);
    assert(!memcmp((void *)p->data,media+offset,1024));
    memset((void *)p->data,0x3c,1024);
#ifdef CM5_NVME_WRITES
    assert(request(p,BMHD_WRITE,7)==2);
    assert(!memcmp((void *)p->data,media+offset,1024));
#else
    assert(request(p,BMHD_WRITE,7)==-3);
#endif
    unsigned prev=commands;
    assert(request(p,BMHD_WRITE,blocks-1)<0 && request(p,BMHD_READ,blocks-1)<0);
    assert(prev==commands);
    free((void *)p);
}
#endif

static void disk(unsigned shift)
{
    memset(&nv,0,sizeof nv);
    memset(pool,0,sizeof pool);
    nv.mem=pool; nv.ready=1; nv.ns=1; nv.stride=4; nv.shift=shift;
    nv.blocks=sizeof media>>shift; nv.queue[1].phase=1;
#ifdef CM5_NVME_CHECK
    unsigned previous=commands;
    nv.stage=10;
    uint32_t r[32], count;
    uint64_t base;
    uint8_t buf[1024]={0};
    assert(cm5_disk_partition(1,&base,&count));
    assert(cm5_disk_io(NV_FIRST,1,buf,1)==-3);
    assert(nv_sectors(NV_FIRST-1,2,buf,1)==-3);
    assert(nv_sectors(NV_END-1,2,buf,1)==-3);
    assert(commands==previous);
    if (shift==12) {
        assert(nv_sectors(NV_FIRST,1,buf,1)==-3);
        return;
    }
    media[510]=0x55; media[511]=0xaa;
    media[450]=12; media[455]=32; media[459]=4;
    assert(nv_qualification(r,NV_WRITE,1)==32 && r[3]==9);
    assert(nv_qualification(r,NV_SCAN,1)==32 && !r[3]);
    assert(nv_qualification(r,NV_WRITE,2)==32 && r[3]==9);
    assert(nv_qualification(r,NV_WRITE,1)==32 && r[3]==9);
    assert(nv_qualification(r,NV_SCAN,1)==32 && !r[3]);
    assert(nv_qualification(r,NV_WRITE,1)==32 && !r[3] && r[5]==NV_LEN);
    assert(nv_qualification(r,NV_RESTORE,1)==32 && r[3]==9);
    assert(nv_qualification(r,NV_VERIFY,1)==32 && !r[3]);
    assert(nv_qualification(r,NV_RESTORE,1)==32 && !r[3] && r[5]==NV_LEN);
    assert(nv_qualification(r,NV_SCAN,1)==32 && !r[3]);
#else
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
#ifdef BM_FAT_HOST_TEST
    guest(shift);
#endif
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
#endif
}

int main(void)
{
    nv_init(); assert(nv.stage==1 && !nv.ready);
    disk(9); disk(12);
    assert(!cm5_fan_stalled(0,0,5000));
    assert(cm5_fan_stalled(20,9,5000) && !cm5_fan_stalled(20,10,5000));
    assert(cm5_fan_stalled(100,0,1000) && !cm5_fan_stalled(100,2,1000));
    assert(cm5_fan_duty(0,0,0)==100 && cm5_fan_duty(30000,0,1)==100);
    assert(cm5_fan_duty(40000,100,0)==0 && cm5_fan_duty(59999,0,0)==0);
    assert(cm5_fan_duty(60000,0,0)==20 && cm5_fan_duty(55000,20,0)==20);
    assert(cm5_fan_duty(54999,20,0)==0 && cm5_fan_duty(63000,20,0)==20);
    assert(cm5_fan_duty(64000,20,0)==30 && cm5_fan_duty(62000,30,0)==30);
    assert(cm5_fan_duty(66000,0,0)==40 && cm5_fan_duty(69000,40,0)==60);
    assert(cm5_fan_duty(72000,60,0)==80 && cm5_fan_duty(75000,80,0)==100);
    for (unsigned bits=16;bits<=32;bits+=16)
        assert(cm5_scale_probe(1280,720,bits) && cm5_scale_probe(1920,1080,bits));
    printf("%u RAM-backed NVMe commands, cooling curve and pixel checks passed\n",commands);
}
