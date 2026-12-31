/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_mmu.h"
#include <assert.h>
#include <stdio.h>
#include <time.h>

static uint32_t ram[4096];
static unsigned reads;
static bool readonly;
static bool read32(void *bus, uint32_t addr, uint32_t *value)
{
    reads++;
    if ((addr & 3) || addr >= sizeof(ram))
        return false;
    *value = ((uint32_t *)bus)[addr / 4];
    return true;
}
static bool write32(void *bus, uint32_t addr, uint32_t value)
{
    if (readonly || (addr & 3) || addr >= sizeof(ram))
        return false;
    ((uint32_t *)bus)[addr / 4] = value;
    return true;
}
/* Build each mapping top down from independently sampled table indices.
 * Derive the expected outcome from the generated policy, without walking
 * descriptors in the oracle. Repeat on a hot ATC then remap the page. */
static uint32_t seed = 68060;
static uint32_t sample32(void)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static void random_walks(void)
{
    for (unsigned page=4096; page<=8192; page*=2) {
        struct m060_mmu m = {.root={0x200,0x400}, .tcr=page==4096 ? 0x8000 : 0xc000,
            .bus=ram, .read32=read32, .write32=write32};
        for (unsigned trial=0; trial<32768; ++trial) {
            unsigned a = sample32()%128, b = sample32()%128, c = sample32()%(262144/page);
            unsigned off = sample32()%page, bits = sample32();
            bool super = bits&1, fetch = bits&2, write = !fetch && (bits&4);
            unsigned va = (a*128+b)*262144u + c*page + off;
            unsigned target = sample32() & ~(page-1);
            unsigned protect = (bits>>3)&7;
            bool priv = bits&64, indirect = bits&128;
            unsigned missing = (bits>>8)&7;
            unsigned leaf = indirect ? 0x1000/4 : 0x800/4+c;
            ram[m.root[super]/4+a] = missing==1 ? 0 : 0x602 | ((protect&1)<<2);
            ram[0x600/4+b] = missing==2 ? 0 : 0x802 | ((protect&2)<<1);
            if (indirect) ram[0x800/4+c] = 0x1002;
            ram[leaf] = missing==3 ? 0 : target | 1 | (protect&4) | (priv ? 128 : 0);
            enum m060_fault expected = missing==1 ? M060_ROOT : missing==2 ? M060_POINTER :
                missing==3 ? M060_PAGE : priv && !super ? M060_SUPERVISOR :
                protect && write ? M060_WRITE_PROTECT : M060_OK;
            m060_flush(&m, false, true, va, super);
            uint32_t pa;
            for (unsigned hot=0; hot<2; ++hot) {
                enum m060_fault got = m060_translate(&m, va, super, fetch, write, &pa);
                if (got!=expected || (!got && pa!=target+off)) {
                    fprintf(stderr, "MMU seed 68060 page %u trial %u VA %08x policy %08x\n",
                            page, trial, va, bits);
                    assert(0);
                }
            }
            if (!expected) {
                assert((ram[leaf]&24)==(write ? 24u : 8u));
                ram[leaf] = (target ^ page) | 1;
                m060_flush(&m, false, true, va, super);
                assert(!m060_translate(&m,va,super,fetch,write,&pa) && pa==(target^page)+off);
            }
        }
    }
    puts("65536 seeded MMU mappings, hot translations and remaps passed");
}

/* Visit a full ATC in a shuffled order, with separate user/supervisor
 * aliases. Periodically remap a page and invalidate only that VA. */
static void resident(void)
{
    struct m060_mmu m={.root={0x200,0x400},.tcr=0x8000,
        .bus=ram,.read32=read32,.write32=write32};
    for (unsigned s=0;s<2;s++) {
        ram[(0x200+s*512)/4]=0x602+s*512;
        ram[(0x600+s*512)/4]=0xa02+s*256;
        for (unsigned j=0;j<32;j++) ram[(0xa00+s*256)/4+j]=((j+32*s)<<12)|1;
    }
    uint32_t pa, sum=0;
    for (unsigned j=0;j<64;j++)
        assert(!m060_translate(&m,(j%32)<<12,j>=32,0,0,&pa) && pa==j*4096);
    unsigned before=reads;
#ifdef M060_TIMING
    clock_t start=clock();
#endif
    for (unsigned i=0;i<2000000;i++) {
        unsigned j=(i*37)&63;
        assert(!m060_translate(&m,((j%32)<<12)+11,j>=32,0,0,&pa));
        assert(pa==j*4096+11);
        sum+=pa;
    }
    assert(reads==before);
    assert(sum==0x162bb180u);
#ifdef M060_TIMING
    printf("Full data ATC %.2f ns/hit (%x)\n",1e9*(clock()-start)/CLOCKS_PER_SEC/2000000,sum);
#endif
    for (unsigned i=0;i<8192;i++) {
        unsigned j=sample32()%32, s=sample32()%2, bank=sample32()%2;
        unsigned entry=(0xa00+s*256)/4+j;
        ram[entry]=(sample32()&~4095u)|1;
        m060_flush(&m,false,true,j<<12,s);
        for (unsigned k=0;k<2;k++) {
            assert(!m060_translate(&m,j<<12,k,bank,0,&pa));
            assert(pa==(ram[(0xa00+k*256)/4+j]&~4095u));
        }
    }
}

/* Compare every admitted shortcut with the full translation. Denials
 * and first writes must instead keep the normal walk and fault path. */
static void hint_tests(void)
{
    for (unsigned shift=12; shift<=13; shift++)
    for (unsigned ins=0; ins<2; ins++)
    for (unsigned super=0; super<2; super++)
    for (unsigned flags=0; flags<8; flags++) {
        struct m060_mmu m={.tcr=shift==12 ? 0x8000 : 0xc000};
        uint32_t va=(7u<<shift)+0x326, pa=0, ref=0;
        unsigned tag=7^(super ? 32 : 0);
        unsigned attrs=(flags&1 ? 4:0)|(flags&2 ? 16:0)|(flags&4 ? 128:0);
        m.hint[ins][tag]=37;
        struct m060_entry *entry=&m.atc[ins][37];
        *entry=(struct m060_entry){7u<<shift,0x500000,attrs,true,super};
        for (unsigned write=0;write<=!ins;write++) {
            bool allowed=(super || !(attrs&128)) && (!write || (attrs&20)==16);
            assert(m060_atc_hit(&m,va,super,ins,write,&pa)==allowed);
            if (allowed) {
                assert(!m060_translate(&m,va,super,ins,write,&ref));
                assert(pa==ref && ref==0x500326);
            }
        }
        assert(!m060_atc_hit(&m,va,!super,ins,0,&pa));
        assert(!m060_atc_hit(&m,va,super,!ins,0,&pa));
        assert(!m060_atc_hit(&m,va+(64u<<shift),super,ins,0,&pa));
        m.ttr[ins][1]=0xc004;
        assert(!m060_atc_hit(&m,va,super,ins,0,&pa));
        m.ttr[ins][1]=0;
        m.tcr|=0xc00;
        assert(!m060_atc_hit(&m,va,super,ins,0,&pa));
        m.tcr&=~0xc00;
        m060_flush(&m,false,true,va,super);
        assert(!m060_atc_hit(&m,va,super,ins,0,&pa));
    }
}

static void crossing(unsigned page);
int main(void)
{
    hint_tests();
    struct m060_mmu m = {.root = {0x200, 0x400}, .bus = ram, .read32 = read32, .write32 = write32};
    uint32_t pa = 0, va = 0xffffffff;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == va);
    m.ttr[0][0] = 0xfe018004;
    assert(m060_translate(&m, va, 0, 0, 1, &pa) == M060_WRITE_PROTECT);
    assert(!m060_translate(&m, va, 1, 0, 1, &pa));
    m.tcr = 0x8000;
    assert(m060_translate(&m, va, 0, 1, 0, &pa) == M060_ROOT);
    m.ttr[0][0] = 0;
    unsigned root = 0x200 / 4 + 127, pointer = 0x600 / 4 + 127, page = 0x800 / 4 + 63;
    ram[root] = 0x602;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_POINTER);
    ram[pointer] = 0x803;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_PAGE);
    ram[page] = 0x12345001;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0x12345fff);
    assert(ram[root] == 0x60a && ram[pointer] == 0x80b && ram[page] == 0x12345009);
    unsigned n = reads;
    assert(!m060_translate(&m, va - 1, 0, 0, 0, &pa) && reads == n);
    assert(!m060_translate(&m, va, 0, 0, 1, &pa) && ram[page] == 0x12345019);
    ram[page] = 0x23456001;
    assert(!m060_translate(&m, va, 0, 1, 0, &pa) && pa == 0x23456fff);
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0x12345fff);
    m060_flush(&m, 0, 1, va, 0);
    ram[root] |= 4;
    assert(m060_translate(&m, va, 0, 0, 1, &pa) == M060_WRITE_PROTECT && !(ram[page] & 16));
    ram[root] &= ~4u;
    ram[page] = 0x881;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_SUPERVISOR);
    ram[0x400 / 4 + 127] = 0x602;
    assert(!m060_translate(&m, va, 1, 0, 0, &pa));
    m060_flush(&m, 1, 1, 0, 0);
    m.tcr = 0xc000;
    ram[pointer] = 0x882;
    ram[page] = 0x902;
    ram[0x900 / 4] = 0x902;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_INDIRECT);
    ram[0x900 / 4] = 0xabcde401;
    readonly = true;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_BUS);
    readonly = false;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0xabcdffff);
    ram[page] = 0xfffff002;
    m060_flush(&m, 1, 0, 0, 0);
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0xabcdffff);
    m060_flush(&m, 1, 1, 0, 0);
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_BUS);
    m.tcr |= 0x2000;
    ram[page] = 0x10001;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0x11fff);
    ram[page] = 0;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_PAGE);
    crossing(4096);
    crossing(8192);
    random_walks();
    resident();
    puts("060 split writes, fault retry, fetch and invalidation passed");
    puts("68060 software table walk, permission and ATC checks passed");
}
static uint8_t memory[32768];
static unsigned writes, invalidations;
static bool transfer(void *bus, uint32_t addr, uint8_t *bytes, uint32_t n, bool write)
{
    assert(bus == ram);
    if (addr >= sizeof(memory) || n > sizeof(memory) - addr)
        return false;
    if (write)
        ++writes;
    for (unsigned i = 0; i < n; ++i) {
        if (write)
            memory[addr + i] = bytes[i];
        else
            bytes[i] = memory[addr + i];
    }
    return true;
}
static void invalidate(void *bus, uint32_t addr, uint32_t n)
{
    assert(bus == ram && addr < sizeof(memory) && n && writes == invalidations + 1);
    ++invalidations;
}
static void crossing(unsigned page)
{
    struct m060_mmu m = {.root = {0x200, 0x400}, .bus = ram, .read32 = read32,
                          .write32 = write32, .transfer = transfer, .invalidate = invalidate,
                          .tcr = page == 4096 ? 0x8000 : 0xc000};
    ram[0x200 / 4] = 0x602;
    ram[0x600 / 4] = 0x802;
    ram[0x800 / 4] = 0x4001;
    ram[0x804 / 4] = 0x2005;
    uint8_t data[] = {0xfa, 0xce, 0x12, 0x34};
    memory[0x2000] = 0;
    writes = invalidations = 0;
    struct m060_result r = m060_access_bytes(&m, page - 1, false, M060_WRITE, data, 4);
    assert(r.fault == M060_WRITE_PROTECT && r.next == page && r.completed == 1);
    assert(invalidations == 1 && memory[0x4000 + page - 1] == 0xfa && !memory[0x2000]);
    ram[0x804 / 4] = 0x2001;
    m060_flush(&m, false, true, r.next, false);
    r = m060_access_bytes(&m, r.next, false, M060_WRITE, data + r.completed, 4 - r.completed);
    assert(!r.fault && r.completed == 3 && invalidations == 2);
    uint8_t copy[4] = {0};
    r = m060_access_bytes(&m, page - 1, false, M060_READ, copy, 4);
    assert(!r.fault && r.completed == 4 && !__builtin_memcmp(data, copy, 4));
    ram[0x804 / 4] = 0xf001;
    r = m060_access_bytes(&m, page - 2, false, M060_FETCH, copy, 4);
    assert(r.fault == M060_BUS && r.completed == 2 && r.next == page);
    assert(invalidations == 2);
    m.tcr = 0;
    m.ttr[0][0] = 0x0000c004;
    r = m060_access_bytes(&m, 0, true, M060_WRITE, data, 1);
    assert(r.fault == M060_WRITE_PROTECT && !r.completed && invalidations == 2);
}
