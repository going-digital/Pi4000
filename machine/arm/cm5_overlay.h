// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include <string.h>
// One bounded sector overlay per trial boot. Caller holds the SD lock.
// A full table rejects further allocations. There is no write-through path.
#ifdef CM5_UTILITIES
#define BENCH_SECTORS 4096u
#else
#define BENCH_SECTORS 1024u
#endif
static uint8_t bench_data[BENCH_SECTORS][512];
static uint32_t bench_lba[BENCH_SECTORS*2], bench_slot[BENCH_SECTORS*2], bench_used;
static uint8_t *bench_lookup(uint32_t lba, int create)
{
    uint32_t k=(lba*2654435761u)>>(32-__builtin_ctz(2*BENCH_SECTORS));
    while (bench_slot[k] && bench_lba[k]!=lba) k=(k+1)%(2*BENCH_SECTORS);
    if (!bench_slot[k]) {
        if (!create || bench_used==BENCH_SECTORS) return NULL;
        bench_slot[k]=++bench_used;
        bench_lba[k]=lba;
    }
    return bench_data[bench_slot[k]-1];
}
static int bench_write(uint32_t lba,uint32_t n,const uint8_t *data)
{
    if (n>BENCH_SECTORS) return -1;
    unsigned needed=0;
    for(unsigned i=0;i<n;i++) if(!bench_lookup(lba+i,0)) needed++;
    if(needed>BENCH_SECTORS-bench_used) return -1;
    for(unsigned i=0;i<n;i++) memcpy(bench_lookup(lba+i,1),data+i*512,512);
    return 0;
}
