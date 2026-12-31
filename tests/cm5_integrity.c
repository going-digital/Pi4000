// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "../machine/arm/cm5_integrity.h"

static uint8_t media[10000*512];
static unsigned calls, fail_at;
static int io(uint64_t start, unsigned n, uint8_t *buf, int write)
{
    assert(start+n<=10000);
    if (write) {
        assert(start>=NV_FIRST && start+n<=NV_END);
        if (++calls==fail_at) return -1;
        memcpy(media+512*start,buf,n*512);
    } else memcpy(buf,media+512*start,n*512);
    return 0;
}

int main(void)
{
    uint32_t r[32]={0};
    const uint32_t seed=123456;
    media[510]=0x55; media[511]=0xaa;
    media[450]=12; media[455]=32; media[459]=4;
    media[NV_FIRST*512-1]=0x78; media[NV_END*512]=0x3b;
    assert(!nv_check(io,10000,NV_SCAN,seed,r));
    assert(nv_check(io,10000,NV_WRITE,0,r)==-5);
    media[450]=0xee;
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-2);
    media[450]=12;
    memcpy(media+512,"EFI PART",8);
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-2);
    memset(media+512,0,8);
    memcpy(media+462,media+446,16);
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-2);
    memset(media+462,0,16);
    media[455]=17;
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-2);
    media[455]=32;
    media[NV_END*512-1]=1;
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-4 && !calls);
    media[NV_END*512-1]=0;
    assert(!nv_check(io,10000,NV_WRITE,seed,r));
    assert(r[5]==NV_LEN);
    unsigned saved=calls;
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-4);
    assert(nv_check(io,10000,NV_RESTORE,seed+1,r)==-4);
    assert(!nv_check(io,10000,NV_VERIFY,seed,r));
    media[NV_FIRST*512+1025]^=1;
    assert(nv_check(io,10000,NV_RESTORE,seed,r)==-4 && calls==saved);
    media[NV_FIRST*512+1025]^=1;
    assert(!nv_check(io,10000,NV_RESTORE,seed,r));
    assert(!nv_check(io,10000,NV_SCAN,seed,r));
    assert(media[NV_FIRST*512-1]==0x78 && media[NV_END*512]==0x3b);
    fail_at=calls+3;
    assert(nv_check(io,10000,NV_WRITE,seed,r)==-6);
    assert(nv_check(io,10000,NV_RESTORE,seed,r)==-4 && calls==fail_at);
    puts("Extent, zero precondition, replay, corruption, restore and interrupted write passed");
}
