/* SPDX-License-Identifier: MPL-2.0
 * WP145, disposable boot-time experiment on CPU0. No live guest pages,
 * user mappings, device addresses or controller-supplied descriptors. */
#include <stdint.h>
#include "A64.h"
#include "m060_mmu.h"

enum { PAGES=16, BYTES=4096*PAGES, LOADS=262144, EDITS=512, ROUNDS=3 };
#define BASE (448ULL << 30)
#define MASK 0x000000fffffff000ULL
#define LEAF ((3ULL<<53) | MMU_ACCESS | MMU_ISHARE | MMU_ATTR_CACHED | 3)
static uint64_t l2[512] __attribute__((aligned(4096)));
static uint64_t l3[512] __attribute__((aligned(4096)));
static volatile uint32_t ram[BYTES/4] __attribute__((aligned(4096)));
static uint64_t phys[PAGES];
static struct m060_mmu guest;
static uint32_t desc[0x900/4];
static uint32_t report[40];
static unsigned ready;
uint32_t m060_metrics[M060_METRICS];

void m060_shadow_counts(uint32_t *dst)
{
    _Static_assert(M060_METRICS==8,"WP145 counter report");
    for (unsigned i=0;i<M060_METRICS;i++)
        dst[i]=__atomic_load_n(m060_metrics+i,__ATOMIC_RELAXED);
}
extern uint64_t *m060_shadow_root(void);

static uint64_t counter(void)
{
    uint64_t n;
    __asm__ volatile("isb; mrs %0,cntvct_el0" : "=r"(n) :: "memory");
    return n;
}

static uint64_t probe(uintptr_t va, int write)
{
    uint64_t par;
    if (write) __asm__ volatile("at s1e1w,%0" :: "r"(va) : "memory");
    else __asm__ volatile("at s1e1r,%0" :: "r"(va) : "memory");
    __asm__ volatile("isb; mrs %0,par_el1" : "=r"(par) :: "memory");
    return par;
}

static uint64_t backing(uintptr_t va)
{
    uint64_t par=probe(va,1);
    if ((par&1) || (par>>56)!=ATTR_CACHED || (va&4095)) return 0;
    return par&MASK;
}

static void sync_all(void)
{
    __asm__ volatile("dsb ishst; tlbi vmalle1is; dsb ish; isb" ::: "memory");
}

/* Break before make. Invalidate every half of an 8 KiB guest page. */
static void replace(unsigned i, unsigned halves, uint64_t leaf)
{
    for (unsigned j=0;j<halves;j++) l3[i+j]=0;
    __asm__ volatile("dsb ishst" ::: "memory");
    for (unsigned j=0;j<halves;j++)
        __asm__ volatile("tlbi vaae1is,%0" :: "r"((BASE>>12)+i+j) : "memory");
    __asm__ volatile("dsb ish; isb" ::: "memory");
    if (leaf) {
        for (unsigned j=0;j<halves;j++)
            l3[i+j]=phys[(leaf&MASK)/4096+j] | (leaf&~MASK);
        __asm__ volatile("dsb ishst; isb" ::: "memory");
    }
}

static void flush_all(void)
{
    m060_flush(&guest,true,true,0,false);
    for (unsigned i=0;i<PAGES;i++) l3[i]=0;
    sync_all();
}

static bool read_desc(void *bus, uint32_t a, uint32_t *v)
{
    (void)bus;
    if (a>=sizeof desc || (a&3)) return false;
    *v=desc[a/4];
    return true;
}
static bool write_desc(void *bus, uint32_t a, uint32_t v)
{
    (void)bus;
    if (a>=sizeof desc || (a&3)) return false;
    desc[a/4]=v;
    return true;
}

/* The emulated table walk owns permissions and U/M updates. A read
 * never grants write access, even when the page descriptor is writable. */
static enum m060_fault fill(unsigned va, bool supervisor, bool write)
{
    unsigned n=(guest.tcr & 0x4000) ? 2 : 1;
    /* The fixture uses the 64-entry data bank with allocation enabled.
     * A refill can evict another live mapping even after a targeted
     * PFLUSH. Revoke the old ARM leaf before returning to the caller. */
    unsigned next=guest.next[0];
    struct m060_entry victim=guest.atc[0][next%64];
    uint32_t pa;
    enum m060_fault f=m060_translate(&guest,va,supervisor,false,write,&pa);
    if (next!=guest.next[0] && victim.valid && victim.logical!=va)
        replace(victim.logical>>12,n,0);
    if (va>BYTES-n*4096 || (va&(n*4096-1))) return M060_BUS;
    if (!f && (pa>BYTES-n*4096 || (pa&(n*4096-1)))) f=M060_BUS;
    replace(va>>12,n,f ? 0 : (pa|LEAF|(write ? 0 : MMU_READ_ONLY)));
    return f;
}

/* Only the two named instructions can be recovered. Never skip a guest
 * instruction or a fault at an unrelated address. */
extern char shadow_store_site[], shadow_load_site[];
static volatile uint32_t aborts, syndrome;
static volatile uintptr_t armed;
bool m060_shadow_abort(uint64_t pc, uint64_t far, uint64_t esr)
{
    if (far!=BASE || (esr>>26)!=0x25 || (esr&(1u<<10)) || armed!=pc)
        return false;
    if (pc!=(uintptr_t)shadow_store_site && pc!=(uintptr_t)shadow_load_site)
        return false;
    syndrome=esr&127;
    aborts++;
    __asm__ volatile("msr elr_el1,%0" :: "r"(pc+4) : "memory");
    return true;
}
static __attribute__((noinline,noclone)) void denied_store(void)
{
    __asm__ volatile(".global shadow_store_site\nshadow_store_site: str wzr,[%0]"
                     :: "r"(BASE) : "memory");
}
static __attribute__((noinline,noclone)) void missing_load(void)
{
    __asm__ volatile(".global shadow_load_site\nshadow_load_site: ldr wzr,[%0]"
                     :: "r"(BASE) : "memory");
}

#define REQUIRE(ok) do { if (!(ok)) return __LINE__; } while (0)
static unsigned exercise(unsigned size, uint32_t *out)
{
    volatile uint32_t *view=(volatile uint32_t *)BASE;
    guest.tcr=size==8192 ? 0xc000 : 0x8000;
    guest.root[0]=guest.root[1]=0x200;
    guest.read32=read_desc;
    guest.write32=write_desc;
    desc[0x200/4]=0x602;
    desc[0x600/4]=0x802;
    uint32_t *page=desc+0x800/4;
    flush_all();
    page[0]=0x8001;
    REQUIRE(fill(0,false,false)==M060_OK && page[0]==0x8009);
    REQUIRE((probe(BASE,0)&(MASK|1))==phys[8] && (probe(BASE,1)&1));
    REQUIRE(view[0]==ram[8192] && view[size/4-1]==ram[8192+size/4-1]);
    REQUIRE(fill(0,false,true)==M060_OK && page[0]==0x8019);
    REQUIRE(!(probe(BASE,1)&1));
    uint32_t saved=ram[8192];
    view[0]=0x12345678;
    REQUIRE(ram[8192]==0x12345678);
    view[0]=saved;
    page[0]=1|M060_WP;
    flush_all();
    REQUIRE(fill(0,false,false)==M060_OK && view[0]==ram[0]);
    REQUIRE((probe(BASE+size-4,1)&1) && view[size/4-1]==ram[size/4-1]);
    unsigned before=aborts;
    armed=(uintptr_t)shadow_store_site;
    denied_store();
    armed=0;
    REQUIRE(aborts==before+1 && syndrome==0x4f && ram[0]==1);
    REQUIRE(fill(0,false,true)==M060_WRITE_PROTECT && !(page[0]&M060_MODIFIED));
    REQUIRE((probe(BASE,0)&1) && (probe(BASE+size-4,0)&1));
    armed=(uintptr_t)shadow_load_site;
    missing_load();
    armed=0;
    REQUIRE(aborts==before+2 && syndrome==7);
    page[0]=1|M060_SUPER;
    flush_all();
    REQUIRE(fill(0,true,false)==M060_OK && view[0]==1);
    REQUIRE(fill(0,false,false)==M060_SUPERVISOR && (probe(BASE,0)&1));
    page[0]=0;
    flush_all();
    REQUIRE(fill(0,false,false)==M060_PAGE);
    page[0]=BYTES|1;
    REQUIRE(fill(0,false,false)==M060_BUS && (probe(BASE,0)&1));
    for (unsigned r=0;r<ROUNDS;r++) {
        /* Re-establish an all-hit working set after the eviction stress. */
        flush_all();
        for (unsigned a=0;a<BYTES;a+=size) {
            page[a/size]=(a^32768u)|1;
            REQUIRE(fill(a,false,false)==M060_OK);
        }
        for (unsigned i=0;i<BYTES/4;i++) REQUIRE(view[i]==ram[i^8192]);
        uint32_t sum=0, shadow=0, soft=0;
        uint64_t t=counter();
        for (unsigned i=0;i<LOADS;i++) sum+=ram[(i*1031)&16383];
        out[0]=counter()-t;
        t=counter();
        for (unsigned i=0;i<LOADS;i++) shadow+=view[(i*1031)&16383];
        out[1]=counter()-t;
        t=counter();
        for (unsigned i=0;i<LOADS;i++) {
            uint32_t a;
            REQUIRE(m060_atc_hit(&guest,((i*1031)&16383)*4,false,false,false,&a));
            soft+=ram[a/4];
        }
        out[2]=counter()-t;
        REQUIRE(sum==shadow && sum==soft && sum==2147614720u);
        t=counter();
        for (unsigned i=0;i<EDITS;i++) {
            page[0]=((i&1)<<15)|1;
            m060_flush(&guest,false,true,0,false);
            REQUIRE(fill(0,false,false)==M060_OK && view[0]==ram[(i&1)<<13]);
        }
        out[3]=counter()-t;
        /* Repeated refills must have evicted every other data entry. */
        for (unsigned a=size;a<BYTES;a+=4096) REQUIRE(probe(BASE+a,0)&1);
        armed=(uintptr_t)shadow_store_site;
        before=aborts;
        t=counter();
        for (unsigned i=0;i<EDITS;i++) denied_store();
        out[4]=counter()-t;
        armed=0;
        REQUIRE(aborts==before+EDITS && syndrome==0x4f && ram[8192]==saved);
        out+=5;
    }
    return 0;
}

void m060_shadow_run(void)
{
    if (__atomic_load_n(&ready,__ATOMIC_ACQUIRE)) return;
    uint64_t saved, tcr, hz;
    __asm__ volatile("mrs %0,par_el1; mrs %1,tcr_el1; mrs %2,cntfrq_el0"
                     : "=r"(saved),"=r"(tcr),"=r"(hz));
    report[0]=1;
    report[1]=hz;
    report[2]=LOADS;
    report[3]=EDITS;
    if ((tcr&0xc03f)!=25 || !hz) goto done;
    uint64_t *root=m060_shadow_root();
    if (!root || root[BASE>>30]) goto done;
    report[0]=2;
    uint64_t dir=backing((uintptr_t)l2), table=backing((uintptr_t)l3);
    if (!dir || !table) goto done;
    for (unsigned i=0;i<PAGES;i++) {
        phys[i]=backing((uintptr_t)ram+i*4096);
        if (!phys[i]) goto done;
    }
    for (unsigned i=0;i<BYTES/4;i++) ram[i]=i+1;
    l2[0]=table|3;
    __asm__ volatile("dsb ishst" ::: "memory");
    root[BASE>>30]=dir|3;
    sync_all();
    report[0]=exercise(4096,report+5);
    if (!report[0]) report[0]=exercise(8192,report+20);
    armed=0;
    root[BASE>>30]=0;
    sync_all();
    report[4]=aborts;
    if (!(probe(BASE,0)&1) || !(probe(BASE+BYTES-4,0)&1)) report[0]=3;
done:
    __asm__ volatile("msr par_el1,%0" :: "r"(saved));
    __atomic_store_n(&ready,1,__ATOMIC_RELEASE);
}

unsigned m060_shadow_report(uint32_t *dst)
{
    if (!__atomic_load_n(&ready,__ATOMIC_ACQUIRE)) return 0;
    for (unsigned i=0;i<35;i++) dst[i]=report[i];
    return 35;
}
