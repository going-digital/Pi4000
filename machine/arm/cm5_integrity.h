// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

/* Mix the byte offset and run nonce to expose stale or reordered sectors. */
static inline void cm5_pattern(uint8_t *p, unsigned n, uint32_t offset, uint32_t nonce)
{
    while (n--) {
        uint32_t v=(offset++ ^ nonce)*0x9e3779b1u;
        v=(v^(v>>16))*0x85ebca6bu;
        *p++=(uint8_t)((v^(v>>13))>>24);
    }
}

#include "cm5_disk.h"
#include "bm_crypto.h"
#include <string.h>

/* Opt-in fixture for an explicitly reserved 1 MiB hole on 512-byte media.
   No addresses or user data are accepted over the network. */
enum { NV_FIRST=4096, NV_LEN=2048, NV_END=NV_FIRST+NV_LEN,
       NV_SCAN=4, NV_WRITE=5, NV_VERIFY=6, NV_RESTORE=7 };
typedef int (*nv_io_fn)(uint64_t, unsigned, uint8_t *, int);
static int nv_gap_mbr(const uint8_t *p, uint64_t size)
{
    if (p[510]!=0x55 || p[511]!=0xaa || size>UINT32_MAX) return 0;
    unsigned count=0;
    for (unsigned i=0;i<4;i++) {
        const uint8_t *e=p+446+16*i;
        uint64_t first=cm5_le32(e+8), n=cm5_le32(e+12);
        if (!e[4] && !first && !n) continue;
        if ((e[4]!=0x0b && e[4]!=0x0c && e[4]!=0x83) ||
            first<8192 || !n || first+n>size) return 0;
        for (unsigned j=0;j<i;j++) {
            const uint8_t *b=p+446+16*j;
            uint64_t a=cm5_le32(b+8), z=cm5_le32(b+12);
            if (first<a+z && a<first+n) return 0;
        }
        count++;
    }
    return count!=0;
}

/* SHA-256 of the entire prefix outside the fixture and the first 4 KiB
   of the following region. Enforce guard checks again after each write. */
static int nv_guard(nv_io_fn io, uint64_t blocks, uint8_t hash[32], uint8_t *buf)
{
    bm_sha256_t h;
    bm_sha256_init(&h);
    for (unsigned i=0;i<=8192;i+=8) {
        if (i>=NV_FIRST && i<NV_END) continue;
        if (io(i,8,buf,0)) return -1;
        if (!i && (!nv_gap_mbr(buf,blocks) || !memcmp(buf+512,"EFI PART",8))) return -2;
        bm_sha256_update(&h,buf,4096);
    }
    bm_sha256_final(&h,hash);
    return 0;
}

static int nv_match(nv_io_fn io, uint32_t nonce, uint8_t *buf, uint8_t *expect,
                    uint8_t hash[32], uint32_t *bad)
{
    bm_sha256_t h;
    bm_sha256_init(&h);
    *bad=UINT32_MAX;
    for (unsigned i=0;i<NV_LEN;i+=8) {
        if (io(NV_FIRST+i,8,buf,0)) return -3;
        if (nonce) cm5_pattern(expect,4096,512*i,nonce);
        else memset(expect,0,4096);
        if (memcmp(buf,expect,4096) && *bad==UINT32_MAX) *bad=i;
        bm_sha256_update(&h,buf,4096);
    }
    bm_sha256_final(&h,hash);
    return *bad==UINT32_MAX ? 0 : -4;
}

static int nv_check(nv_io_fn io, uint64_t blocks, unsigned action, uint32_t nonce,
                    uint32_t *report)
{
    static uint8_t buf[16384], expect[4096];
    uint8_t guard[32], end[32], hash[32]={0};
    if (action<NV_SCAN || action>NV_RESTORE || !nonce || blocks<8200) return -5;
    int rc=nv_guard(io,blocks,guard,buf);
    if (rc) return rc;
    memcpy(&report[8],guard,32);
    rc=nv_match(io,action>=NV_VERIFY ? nonce:0,buf,expect,hash,&report[4]);
    memcpy(&report[16],hash,32);
    if (rc || action==NV_SCAN || action==NV_VERIFY) return rc;
    /* Deliberately cross controller page boundaries and wrap both queues. */
    const unsigned lengths[]={1,7,13,3,31,2,8,17};
    for (unsigned i=0,k=0;i<NV_LEN;k++) {
        unsigned n=lengths[k%8];
        if (n>NV_LEN-i) n=NV_LEN-i;
        if (action==NV_WRITE) cm5_pattern(buf,n*512,i*512,nonce);
        else memset(buf,0,n*512);
        if (io(NV_FIRST+i,n,buf,1)) return -6;
        i+=n;
        report[5]=i;
    }
    rc=nv_match(io,action==NV_WRITE ? nonce:0,buf,expect,hash,&report[4]);
    memcpy(&report[24],hash,32);
    if (rc) return rc;
    if (nv_guard(io,blocks,end,buf) || memcmp(guard,end,32)) return -7;
    return 0;
}
