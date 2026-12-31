/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_mmu.h"
#include <assert.h>
#include <stdio.h>

static uint32_t table[1024];
static unsigned revoked, victim;
void m060_window_revoke(unsigned slot)
{
    assert(slot<64);
    ++revoked;
    victim=slot;
}
static bool read32(void *bus,uint32_t a,uint32_t *v)
{
    (void)bus;
    assert(a<sizeof table && !(a&3));
    *v=table[a/4];
    return true;
}
static bool write32(void *bus,uint32_t a,uint32_t v)
{
    (void)bus;
    assert(a<sizeof table && !(a&3));
    table[a/4]=v;
    return true;
}

int main(void)
{
    for (unsigned shift=12;shift<=13;shift++)
    for (unsigned bank=32;bank<=64;bank+=32) {
        struct m060_mmu m={.root={0x200,0x200},.read32=read32,.write32=write32};
        m.tcr=0x8000 | (shift==13 ? 0x4000 : 0) | (bank==32 ? 0x800 : 0);
        table[0x200/4]=0x602;
        table[0x600/4]=0x802;
        table[0x800/4]=0x50000001;
        table[0x804/4]=0x51000001;
        uint32_t pa;
        revoked=0;
        assert(!m060_translate(&m,0,false,false,false,&pa));
        assert(!revoked && table[0x800/4]==0x50000009);
        /* The first write may replace both the mapping and its rights. */
        table[0x800/4]=0x52000001;
        assert(!m060_translate(&m,0,false,false,true,&pa));
        assert(revoked==1 && !victim && pa==0x52000000);
        assert(table[0x800/4]==0x52000019);
        assert(!m060_translate(&m,0,false,true,false,&pa));
        assert(revoked==1);
        m.next[0]=bank;
        assert(!m060_translate(&m,1u<<shift,false,false,false,&pa));
        assert(revoked==2 && !victim);
        m060_flush(&m,false,true,1u<<shift,true);
        assert(revoked==2);
        m060_flush(&m,false,true,(2u<<shift)-1,false);
        assert(revoked==3 && !victim);
        table[0x804/4]=0x51000405;
        assert(!m060_translate(&m,1u<<shift,false,false,false,&pa));
        assert(m060_translate(&m,1u<<shift,false,false,true,&pa)==M060_WRITE_PROTECT);
        assert(!(table[0x804/4]&16));
        m060_flush(&m,true,false,0,false);
        assert(revoked==3);
        m060_flush(&m,true,true,0,false);
        assert(revoked==4 && victim==1);
    }
    puts("WP148 slot replacement, permission and flush checks passed");
}
