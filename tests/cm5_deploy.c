// SPDX-License-Identifier: MIT
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include "lab.h"
#define DATA (2048+32+2*1024)
#define START (DATA+32)
static uint8_t disk[START+16384][512];
static unsigned writes;
uint32_t bm_sd_sectors(void) { return 1000000; }
static void sd_lock(void) {}
static void sd_unlock(void) {}
static int bm_sd_read(uint32_t lba,uint32_t n,void *out)
{
    assert(lba+n<=START+16384);
    memcpy(out,disk[lba],n*512);
    return 0;
}
static int xfer(uint32_t lba,uint32_t n,uint8_t *p,int read)
{
    assert(!read && lba>=START && lba+n<=START+16384);
    memcpy(disk[lba],p,n*512);
    writes++;
    return 0;
}
#include "cm5_deploy.inc"
int lab_control(unsigned a) { return a==3 && deploy_valid(); }
void lab_contact(void) {}
int lab_restarting(void) { return 0; }
static void put32(uint8_t *p,uint32_t n)
{
    for(int i=0;i<4;i++) p[i]=n>>(8*i);
}
void setup(void)
{
    uint8_t *m=disk[0], *b=disk[2048], *e=disk[DATA];
    m[450]=12;
    put32(m+454,2048); put32(m+458,120000); put32(m+470,122048);
    m[510]=b[510]=85; m[511]=b[511]=170;
    b[12]=2; b[13]=1; b[14]=32; b[16]=2;
    put32(b+32,119996); put32(b+36,1024); put32(b+44,2);
    memcpy(e,"WP118   IMG",11);
    put32(e+26,34); put32(e+28,8388608);
    for(unsigned i=34;i<34+16384;i++) {
        for(unsigned f=2080;f<=3104;f+=1024)
            put32(disk[f+i/128]+4*(i%128),i==34+16383 ? 0xfffffff : i+1);
    }
    assert(!slot_open());
    assert(slot_io(SLOT_SECTORS,1,m,1));
    assert(slot_io(1,SLOT_SECTORS,m,1));
    disk[3104][136]^=1;
    assert(slot_open());
    disk[3104][136]^=1;
    assert(!slot_open());
}
unsigned write_count(void) { return writes; }
void corrupt(void) { disk[START+4][55]^=1; }
