/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* Single CPU writer. Only the normal quick dispatcher may publish a target.
 * A collision discards a hint, never the underlying translation. */
enum {
    CHAIN_FOLD = 8, CHAIN_SET_BITS = 7, CHAIN_SETS = 1 << CHAIN_SET_BITS,
    CHAIN_HOPS = 8, CHAIN_HOLD = 15
};

struct ChainTarget { uintptr_t entry; uint32_t pc; };
/* Use the padding after the second tag for the replacement countdown. */
struct ChainSet {
    struct ChainTarget first;
    uintptr_t second_entry;
    uint32_t second_pc, hold;
};
struct ChainCache {
    struct ChainSet set[CHAIN_SETS];
    volatile uint32_t *request;
    uint32_t seen, remaining;
};
_Static_assert(sizeof(struct ChainSet) == 32, "A64 chain set stride");
_Static_assert(offsetof(struct ChainCache, request) == 4096, "chain table size");

static inline struct ChainSet *chain_slot(struct ChainCache *c, uint32_t pc)
{
    /* Keep the 8-bit fold independent of the 7-bit set index. */
    return &c->set[((pc ^ (pc >> CHAIN_FOLD)) >> 1) & (CHAIN_SETS - 1)];
}

static inline void chain_clear(struct ChainCache *c)
{
    c->remaining = 0;
    for (unsigned i = 0; i < CHAIN_SETS; i++)
        c->set[i] = (struct ChainSet){0};
}

static inline void chain_drop(struct ChainCache *c, uint32_t pc)
{
    struct ChainSet *s = chain_slot(c, pc);
    if (s->first.pc == pc) {
        s->first.entry = s->second_entry;
        s->first.pc = s->second_pc;
    } else if (s->second_pc != pc) {
        return;
    }
    s->second_entry = 0;
    s->second_pc = s->hold = 0;
}

static inline void chain_publish(struct ChainCache *c, uint32_t pc, uintptr_t entry)
{
    if (!pc || (pc & 1) || !entry) return;
    struct ChainSet *s = chain_slot(c, pc);
    if (s->first.pc == pc) {
        s->first.entry = entry;
        return;
    }
    if (s->second_pc == pc) {
        s->second_entry = entry;
        return;
    }
    /* On oversubscription, let the dispatcher handle transient conflicts.
     * Bound the hold so a new working set can displace both old targets. */
    if (s->second_entry) {
        if (s->hold) {
            --s->hold;
            return;
        }
        s->hold = CHAIN_HOLD;
    }
    s->second_entry = s->first.entry;
    s->second_pc = s->first.pc;
    s->first = (struct ChainTarget){entry, pc};
}

static inline void chain_begin(struct M68KState *cpu, struct ChainCache *c,
                               volatile uint32_t *frame, uint32_t seen, uint32_t sr)
{
    cpu->Chain = NULL;
    if (cpu->THROTTLE || (sr & (SR_T0 | SR_T1))) return;
    c->request = frame;
    c->seen = seen;
    c->remaining = CHAIN_HOPS;
    cpu->Chain = c;
}

/* All guest registers and flags have been committed by the caller.
 * Use only scratch GPRs and preserve NZCV. x12 and LastPC must change
 * together on a hit. On a miss return to the regular dispatcher. */
static inline void emit_chain(struct TranslatorContext *ctx, unsigned pc)
{
    /* Patch only CBZ/CBNZ immediates, after the return address is known. */
    uint32_t *guard[7];
    unsigned n = 0;
#define CHAIN_GUARD(op) do { guard[n++] = ctx->tc_CodePtr; EMIT(ctx, op); } while (0)
    EMIT(ctx, mov_simd_to_reg(0, CTX_POINTER),
         ldr64_offset(0, 1, offsetof(struct M68KState, Chain)));
    CHAIN_GUARD(cbz_64(1, 0));
    EMIT(ctx, ldr64_offset(0, 2, offsetof(struct M68KState, INT64)));
    CHAIN_GUARD(cbnz_64(2, 0));
    CHAIN_GUARD(cbz_64(12, 0));
    EMIT(ctx, ldr_offset(1, 3, offsetof(struct ChainCache, remaining)));
    CHAIN_GUARD(cbz(3, 0));
    EMIT(ctx,
        ldr64_offset(1, 4, offsetof(struct ChainCache, request)),
        ldr_offset(1, 5, offsetof(struct ChainCache, seen)),
        ldr_offset(4, 4, 0),
        eor_reg(4, 4, 5, LSL, 0));
    CHAIN_GUARD(cbnz(4, 0));
    EMIT(ctx,
        eor_reg(2, pc, pc, LSR, CHAIN_FOLD),
        ubfx(2, 2, 1, CHAIN_SET_BITS),
        add64_reg(2, 1, 2, LSL, 5),
        ldr_offset(2, 4, offsetof(struct ChainSet, first.pc)),
        ldr64_offset(2, 5, offsetof(struct ChainSet, first.entry)),
        eor_reg(4, 4, pc, LSL, 0));
    /* Probe the second way only on a tag mismatch. Both hits must
     * pass the same non-null entry check and update LastPC and x12. */
    uint32_t *hit = ctx->tc_CodePtr;
    EMIT(ctx,
        cbz(4, 0),
        ldr_offset(2, 4, offsetof(struct ChainSet, second_pc)),
        ldr64_offset(2, 5, offsetof(struct ChainSet, second_entry)),
        eor_reg(4, 4, pc, LSL, 0));
    CHAIN_GUARD(cbnz(4, 0));
    *hit = cbz(4, ctx->tc_CodePtr - hit);
    CHAIN_GUARD(cbz_64(5, 0));
#undef CHAIN_GUARD
    EMIT(ctx,
        sub_immed(3, 3, 1),
        str_offset(1, 3, offsetof(struct ChainCache, remaining)),
        mov_reg_to_simd(CTX_LAST_PC, pc),
        add64_immed(12, 5, 0),
        br(12));
    for (unsigned i = 0; i < n; i++)
        *guard[i] |= I32((uint32_t)(ctx->tc_CodePtr - guard[i]) << 5);
    EMIT(ctx, bx_lr());
}
