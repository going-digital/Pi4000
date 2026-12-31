// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

/* Explicitly assigned primary MBR data slice. The guest sees 512-byte
   sectors. Refuse GPT, extended layouts, aliases and cross-slice writes. */
static inline uint32_t cm5_le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}

static inline int cm5_slice(const uint8_t *mbr, unsigned part, unsigned shift,
                            uint64_t blocks, uint64_t *start, uint32_t *size)
{
    if (!part || part>4 || (shift!=9 && shift!=12) ||
        mbr[510]!=0x55 || mbr[511]!=0xaa) return -1;
    const uint8_t *p=mbr+446+16*(part-1);
    uint64_t first=cm5_le32(p+8), n=cm5_le32(p+12);
    unsigned factor=1u<<(shift-9);
    if (p[4]!=0xda || !first || n<64 || n*factor>UINT32_MAX ||
        first+n>blocks) return -1;
    for (unsigned i=0;i<4;i++) {
        const uint8_t *other=mbr+446+16*i;
        if (p==other || !other[4]) continue;
        unsigned type=other[4];
        uint64_t a=cm5_le32(other+8), b=cm5_le32(other+12);
        if (type==0xee || type==5 || type==15 || type==0x85 ||
            !a || !b || a+b>blocks || (first<a+b && a<first+n)) return -1;
    }
    *start=first*factor;
    *size=n*factor;
    return 0;
}

int cm5_disk_partition(unsigned part, uint64_t *start, uint32_t *blocks);
int cm5_disk_io(uint64_t lba, unsigned n, uint8_t *buf, int write);
