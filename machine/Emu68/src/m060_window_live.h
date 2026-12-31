/* SPDX-License-Identifier: MPL-2.0
 * WP148. Included by ExecutionLoop so that every helper reserves the
 * live 68k registers. Single writer on the emulation core. */
#include "A64.h"
#define WINDOW_BASE (450ULL<<30)
#define WINDOW_MASK 0x000000fffffff000ULL
#define WINDOW_LEAF ((3ULL<<53)|MMU_ACCESS|MMU_ISHARE|MMU_ATTR_CACHED|3)
static uint64_t directory[512] __attribute__((aligned(4096)));
static uint64_t leaves[512] __attribute__((aligned(4096)));
/* Two leaves per data ATC slot, one per 4K half of an 8K guest page.
 * Tag bit zero distinguishes supervisor and user translations. */
static struct { uint64_t generation; uint32_t tag; } mappings[128];
static bool installed;
static bool window_retry;

static uint64_t window_backing(uintptr_t va, bool write)
{
    uint64_t saved, par;
    __asm__ volatile("mrs %0,par_el1":"=r"(saved));
    if (write) __asm__ volatile("at s1e1w,%0"::"r"(va):"memory");
    else __asm__ volatile("at s1e1r,%0"::"r"(va):"memory");
    __asm__ volatile("isb; mrs %0,par_el1; msr par_el1,%1"
                     :"=&r"(par):"r"(saved):"memory");
    if ((par&1) || (par>>56)!=ATTR_CACHED) return 0;
    return par&WINDOW_MASK;
}

static bool window_install(void)
{
    uint64_t tcr,root;
    __asm__ volatile("mrs %0,tcr_el1; mrs %1,ttbr0_el1":"=r"(tcr),"=r"(root));
    if ((tcr&0xc03f)!=25 || !root || (root&~WINDOW_MASK)) return false;
    uint64_t *table=(uint64_t *)(root+0xffffff9000000000ULL);
    if (table[WINDOW_BASE>>30]) return false;
    uint64_t dir=window_backing((uintptr_t)directory,true);
    uint64_t leaf=window_backing((uintptr_t)leaves,true);
    if (!dir || !leaf) return false;
    directory[0]=leaf|3;
    __asm__ volatile("dsb ishst" ::: "memory");
    table[WINDOW_BASE>>30]=dir|3;
    __asm__ volatile("dsb ishst; tlbi vmalle1is; dsb ish; isb" ::: "memory");
    installed=true;
    return true;
}

static void window_clear(unsigned i)
{
    if (!leaves[i]) return;
    leaves[i]=0;
    __asm__ volatile("dsb ishst; tlbi vaae1is,%0; dsb ish; isb"
                     ::"r"((WINDOW_BASE>>12)+i):"memory");
}

/* Called before the guest data slot changes or becomes invalid. */
void m060_window_revoke(unsigned slot)
{
    window_clear(slot*2);
    window_clear(slot*2+1);
}

static bool window_fill(unsigned i, uint32_t va, bool super, bool store,
                        uint64_t generation)
{
    uint32_t pa;
    if (!m060_atc_hit(&m060_live.mmu,va,super,false,store,&pa)) return false;
    pa &= ~4095u;
    if (!m060_system_ram(sys_memory,pa) || !m060_system_ram(sys_memory,pa+4095))
        return false;
    if (!installed && !window_install()) return false;
    uint64_t backing=window_backing(pa,store);
    if (!backing || generation!=__atomic_load_n(&m060_map_generation,__ATOMIC_ACQUIRE))
        return false;
    window_clear(i);
    mappings[i].generation=generation;
    mappings[i].tag=(va&~4095u)|super;
    leaves[i]=backing|WINDOW_LEAF|(store ? 0 : MMU_READ_ONLY);
    __asm__ volatile("dsb ishst; isb" ::: "memory");
    RECORD(8,1);
    return true;
}

static volatile uintptr_t armed_address;
extern char wp148_rb[],wp148_rw[],wp148_rl[],wp148_wb[],wp148_ww[],wp148_wl[];
bool m060_window_abort(uint64_t pc,uint64_t far,uint64_t esr)
{
    if (far<WINDOW_BASE || far>=WINDOW_BASE+128*4096 || far!=armed_address ||
        (esr>>26)!=0x25 || (esr&0x780)) return false;
    bool store=esr&64;
    unsigned reason=esr&63;
    if (reason!=7 && !(store && reason==15)) return false;
    if (store) {
        if (pc!=(uintptr_t)wp148_wb && pc!=(uintptr_t)wp148_ww && pc!=(uintptr_t)wp148_wl)
            return false;
    } else if (pc!=(uintptr_t)wp148_rb && pc!=(uintptr_t)wp148_rw && pc!=(uintptr_t)wp148_rl)
        return false;
    /* Skip the failed bus cycle AND the success marker. No architectural
     * register, PC, counter or memory write has been committed. */
    __asm__ volatile("msr elr_el1,%0"::"r"(pc+8):"memory");
    return true;
}

/* Each fault site and success marker is an indivisible assembly pair.
 * Keep both operands in distinct scratch registers across an abort. */
static __attribute__((noinline,noclone)) bool window_cycle(uintptr_t address,
                                            unsigned size,bool store,uint32_t *value)
{
    unsigned ok=0,v=store ? *value : 0;
    armed_address=address;
#define SITE(label,op) __asm__ volatile(".global wp148_" #label "\nwp148_" #label ": " \
        op " %w1,[%2]\n mov %w0,#1" : "+&r"(ok),"+&r"(v) : "r"(address) : "memory")
    if (store) {
        if (size==1) SITE(wb,"strb");
        else if (size==2) SITE(ww,"strh");
        else SITE(wl,"str");
    } else {
        if (size==1) SITE(rb,"ldrb");
        else if (size==2) SITE(rw,"ldrh");
        else SITE(rl,"ldr");
    }
#undef SITE
    armed_address=0;
    if (ok && !store) *value=v;
    return ok;
}

static inline bool window_move(uint32_t va,bool super,unsigned size,bool store,uint32_t *value)
{
    struct m060_mmu *m=&m060_live.mmu;
    if (!(m->tcr&0x8000) || ((m->ttr[0][0]|m->ttr[0][1])&0x8000)) return false;
    unsigned shift=(m->tcr&0x4000) ? 13 : 12;
    unsigned slot=m->hint[0][((va>>shift)^(super ? 32 : 0))&63];
    if (slot>=((m->tcr&0x800) ? 32u : 64u)) return false;
    unsigned i=slot*2+((va>>12)&1);
    uint64_t generation=__atomic_load_n(&m060_map_generation,__ATOMIC_ACQUIRE);
    if (!leaves[i] || mappings[i].tag!=((va&~4095u)|super) ||
        mappings[i].generation!=generation) {
        if (!window_fill(i,va,super,store,generation)) return false;
    }
    uintptr_t address=WINDOW_BASE+i*4096+(va&4095);
    if (!window_cycle(address,size,store,value)) {
        RECORD(9,1);
        window_clear(i);
        /* A read filled this alias read-only. Upgrade only if the guest
         * already has M set and both current write checks succeed. The
         * aborted store had no effect. Retry it once, before committing
         * any register changes. First writes still take the full walker. */
        if (!store || !window_fill(i,va,super,true,generation) ||
            !window_cycle(address,size,true,value)) {
            window_clear(i);
            window_retry=true;
            return false;
        }
        RECORD(10,1);
    }
    RECORD((store ? 7 : 6),1);
    return true;
}
