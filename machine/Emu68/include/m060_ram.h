/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The kernel maps the guest system RAM blocks at EL1. Their bounds
 * already exclude the relocated kernel and framebuffer reservations.
 * In particular, Exec's MemList can include the upper bank above Z3. */
static inline bool m060_system_ram(const struct MemoryBlock *blocks, uint32_t addr)
{
    if (addr < 0x01000000 || addr >= 0x80000000) return false;
    for (const struct MemoryBlock *b = blocks; b && (b->mb_Base || b->mb_Size); ++b)
        if (addr >= b->mb_Base && addr - b->mb_Base < b->mb_Size)
            return true;
    return false;
}

/* Page zero never reaches this cache. The caller probes both sides of
 * transfers crossing an ARM page, even with 8 KiB guest pages. */
struct m060_probes {
    struct { uint64_t generation; uint32_t page; } tag[2][64];
};

static inline bool m060_probe_cached(struct m060_probes *cache, uint64_t generation,
                                     uint32_t addr, bool write,
                                     bool (*probe)(uint32_t, bool))
{
    uint32_t page = addr >> 12;
    unsigned i = page & 63;
    if (page && cache->tag[write][i].page == page &&
        cache->tag[write][i].generation == generation) return true;
    if (!probe(addr, write)) return false;
    cache->tag[write][i].page = page;
    cache->tag[write][i].generation = generation;
    return true;
}

/* Access permission must have been established independently for this
 * physical ARM page. A hit must never map a split or device access. */
static inline bool m060_resident_access(const struct m060_probes *cache,
                                      const struct MemoryBlock *ram,
                                      uint64_t generation,uint32_t pa,unsigned size,bool write)
{
    unsigned page=pa>>12, i=page&63;
    return (size==1 || size==2 || size==4) && !(pa&(size-1)) &&
           cache->tag[write][i].page==page && cache->tag[write][i].generation==generation &&
           m060_system_ram(ram,pa) && m060_system_ram(ram,pa+size-1);
}

static inline bool m060_resident_read(const struct m060_probes *cache,
                                      const struct MemoryBlock *ram,
                                      uint64_t generation,uint32_t pa,unsigned size)
{
    return m060_resident_access(cache,ram,generation,pa,size,false);
}
