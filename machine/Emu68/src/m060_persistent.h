/* SPDX-License-Identifier: MPL-2.0
 * Included only by ExecutionLoop, compiled with the guest registers fixed.
 * No calls into the C runtime while those registers are live. */
#include "m060_block.h"
#include "m060_ram.h"

extern struct m060_slot *m060_hot[4096];
/* A stale negative hint can only select normal checked dispatch. */
extern uint32_t m060_cold[4096];
static inline bool resident_candidate(uint32_t pc)
{
    return m060_cold[m060_bucket(pc)]!=(pc|1u);
}

extern struct m060_probes m060_probes_live;
extern uint64_t m060_map_generation;
#ifdef CM5_CPU_TRIAL
extern uint32_t m060_lab_mode;
uint32_t m060_segments[5];
#define RECORD(i,n) __atomic_store_n(m060_segments+i, __atomic_load_n(m060_segments+i,__ATOMIC_RELAXED)+(n), __ATOMIC_RELAXED)
#else
#define RECORD(i,n) ((void)0)
#endif

/* Positive hits only. Use translated physical RAM, never the logical
 * address. No descriptor updates, speculative walks or device reads. */
static inline const uint8_t *resident_ram(uint32_t va, bool super, bool ins, unsigned size)
{
    uint32_t pa;
    if (!m060_atc_hit(&m060_live.mmu,va,super,ins,false,&pa)) return NULL;
    uint64_t generation=__atomic_load_n(&m060_map_generation,__ATOMIC_ACQUIRE);
    if (!m060_resident_read(&m060_probes_live,sys_memory,generation,pa,size)) return NULL;
    return (const uint8_t *)(uintptr_t)pa;
}

static inline bool resident_load(unsigned op, bool super)
{
    uint32_t va, value;
#define READ_A(i,r) case i: __asm__ volatile("mov %w0,w" #r : "=r"(va)); break
    switch (op&7) {
        READ_A(0,13); READ_A(1,14); READ_A(2,15); READ_A(3,16);
        READ_A(4,17); READ_A(5,27); READ_A(6,28); READ_A(7,29);
    }
#undef READ_A
    if (va&3) return false;
    const uint8_t *ram=resident_ram(va,super,false,4);
    if (!ram) return false;
    __builtin_memcpy(&value,ram,4);
    /* Commit only after a successful aligned load. */
#define WRITE_D(i,r) case i: __asm__ volatile("mov w" #r ",%w0" :: "r"(value) : "memory"); break
    switch ((op>>9)&7) {
        WRITE_D(0,19); WRITE_D(1,20); WRITE_D(2,21); WRITE_D(3,22);
        WRITE_D(4,23); WRITE_D(5,24); WRITE_D(6,25); WRITE_D(7,26);
    }
#undef WRITE_D
#define INC_A(i,r) case i: __asm__ volatile("add w" #r ",w" #r ",#4" ::: "memory"); break
    if (op&8) switch (op&7) {
        INC_A(0,13); INC_A(1,14); INC_A(2,15); INC_A(3,16);
        INC_A(4,17); INC_A(5,27); INC_A(6,28); INC_A(7,29);
    }
#undef INC_A
    setSR((getSR()&~15u) | (!value ? SR_Z : value>>31 ? SR_N : 0));
    return true;
}

static __attribute__((noinline)) bool m060_persistent(struct M68KState *ctx)
{
#ifdef CM5_CPU_TRIAL
    if (__atomic_load_n(&m060_lab_mode,__ATOMIC_ACQUIRE)!=6) return false;
#endif
    struct m060_mmu *m=&m060_live.mmu;
    unsigned cacr;
    __asm__ volatile("mov %w0, " REG_CACR_ASM : "=r"(cacr));
    if (!(cacr&CACR_IE) || (cacr&0x4000) || ctx->THROTTLE ||
        m060_live.depth || m060_live.halted || (getSR()&(SR_T0|SR_T1)) ||
        m->root[0]!=ctx->URP || m->root[1]!=ctx->SRP || m->tcr!=ctx->TCR ||
        m->ttr[0][0]!=ctx->DTT0 || m->ttr[0][1]!=ctx->DTT1 ||
        m->ttr[1][0]!=ctx->ITT0 || m->ttr[1][1]!=ctx->ITT1) return false;

    unsigned blocks=0, loads=0, branches=0;
    bool super=(getSR()&SR_S)!=0;
    unsigned depth=(ctx->JIT_CONTROL>>JCCB_INSN_DEPTH)&JCCB_INSN_DEPTH_MASK;
    for (unsigned hop=0;hop<8;++hop) {
        if (hop && (__atomic_load_n(&ctx->INT64,__ATOMIC_ACQUIRE) || ctx->DispatchRequest)) break;
#ifdef EMU68_CHAIN
        if (aga_jit_reval_req!=reval_seen) break;
#endif
        uint32_t pc;
        __asm__ volatile("mov %w0,w18":"=r"(pc)::"memory");
        if ((pc&1) || (hop && !resident_candidate(pc))) break;
        const uint8_t *ram=resident_ram(pc,super,true,2);
        if (!ram) break;
        unsigned op=(ram[0]<<8)|ram[1];
        uint32_t next=pc+2;
        if (m060_short_branch(op)) {
            if (m060_branch_taken((op>>8)&15,m060_guest_sr(getSR()))) next+=(int8_t)op;
            ++branches;
        } else if (m060_direct_load(op)) {
            if (!resident_load(op,super)) break;
            ++loads;
        } else {
            /* The hint never owns code. Eviction clears bytes, replacement
             * must independently match PC, physical line and every byte. */
            struct m060_slot *s=m060_hot[m060_bucket(pc)];
            if (!s || !s->resident || s->pc!=pc || !s->bytes ||
                (s->bytes!=2 && !s->block) || s->bytes>2*m060_block_limit(pc,depth) ||
                s->lines[0]!=((uintptr_t)ram&~15u) ||
                !m060_system_ram(sys_memory,(uintptr_t)ram+s->bytes-1)) break;
            unsigned i=0;
            for (;i<s->bytes;i++) if (((volatile const uint8_t *)ram)[i]!=s->image[i]) break;
            if (i!=s->bytes) break;
            next=pc+i;
            ARMCode=(void (*)(void))((uintptr_t)s->code | 0x1000000000ULL);
            ARMCode();
            ++blocks;
            uint32_t actual;
            __asm__ volatile("mov %w0,w18":"=r"(actual)::"memory");
            if (actual!=next) { RECORD(4,1); break; }
            continue;
        }
        uint64_t count;
        __asm__ volatile("mov w18,%w1\n mov %0," CTX_INSN_COUNT_ASM
                         "\n add %0,%0,#1\n mov " CTX_INSN_COUNT_ASM ",%0"
                         : "=&r"(count) : "r"(next) : "memory");
    }
    if (!(blocks+loads+branches)) return false;
    RECORD(0,1); RECORD(1,blocks); RECORD(2,loads); RECORD(3,branches);
    return true;
}
#undef RECORD
