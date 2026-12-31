/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* Single CPU writer. Only the normal quick dispatcher may publish a target.
 * A collision discards a hint, never the underlying translation. */
enum {
    CHAIN_FOLD = 8, CHAIN_SET_BITS = 7, CHAIN_SETS = 1 << CHAIN_SET_BITS,
#ifdef CM5_FP_LINK
    /* A mixed FP exit costs one credit. Other exits cost four,
     * retaining the ordinary limit of eight consecutive hops. */
    CHAIN_HOPS = 32,
#else
    CHAIN_HOPS = 8,
#endif
    CHAIN_HOLD = 15,
    CHAIN_SPILL_BITS = 4, CHAIN_SPILL_COUNT = 1 << CHAIN_SPILL_BITS, CHAIN_SPILL_SHIFT = 12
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
    struct ChainTarget overflow[CHAIN_SPILL_COUNT];
};
_Static_assert(sizeof(struct ChainSet) == 32, "A64 chain set stride");
_Static_assert(offsetof(struct ChainCache, request) == 4096, "chain table size");

static inline struct ChainSet *chain_slot(struct ChainCache *c, uint32_t pc)
{
    /* Keep the 8-bit fold independent of the 7-bit set index. */
    return &c->set[((pc ^ (pc >> CHAIN_FOLD)) >> 1) & (CHAIN_SETS - 1)];
}

_Static_assert(sizeof(struct ChainTarget) == 16, "A64 overflow stride");

/* Mix the halfword offset with higher address bits so aligned code
 * does not compete for the same overflow entry. */
static inline struct ChainTarget *chain_spill(struct ChainCache *c, uint32_t pc)
{
    uint32_t key = pc ^ (pc >> CHAIN_SPILL_SHIFT);
    return &c->overflow[(key >> 1) & (CHAIN_SPILL_COUNT - 1)];
}

static inline void chain_clear(struct ChainCache *c)
{
    c->remaining = 0;
    for (unsigned i = 0; i < CHAIN_SPILL_COUNT; i++)
        c->overflow[i] = (struct ChainTarget){0};
    for (unsigned i = 0; i < CHAIN_SETS; i++)
        c->set[i] = (struct ChainSet){0};
}

/* The two columns have independent indices. Fold every significant
 * PC bit into the alternate index, including the high bits of page aliases.
 * Keep this calculation in sync with emit_chain below. */
static inline struct ChainSet *chain_alternate(struct ChainCache *c, uint32_t pc)
{
    uint32_t folded = pc ^ (pc >> 14);
    folded ^= (folded >> 7) ^ (pc >> 24);
    return &c->set[(folded >> 1) & (CHAIN_SETS - 1)];
}

static inline void chain_drop(struct ChainCache *c, uint32_t pc)
{
    struct ChainSet *a = chain_slot(c, pc);
    struct ChainSet *b = chain_alternate(c, pc);
    struct ChainTarget *spill = chain_spill(c, pc);
    if (spill->pc == pc) {
        *spill = (struct ChainTarget){0};
        a->hold = 0;
    }
    /* Never promote the other column in the same row. It can belong
     * to an entirely different primary index. */
    if (a->first.pc == pc) {
        a->first = (struct ChainTarget){0};
        a->hold = 0;
    }
    if (b->second_pc == pc) {
        b->second_entry = 0;
        b->second_pc = 0;
        a->hold = 0;
    }
}

static inline void chain_publish(struct ChainCache *c, uint32_t pc, uintptr_t entry)
{
    if (!pc || (pc & 1) || !entry) return;
    struct ChainSet *a = chain_slot(c, pc);
    if (a->first.pc == pc) {
        a->first.entry = entry;
        return;
    }
    /* Refresh an existing alternate even if its primary has become free.
     * Otherwise two copies could survive with different entry pointers. */
    struct ChainSet *b = chain_alternate(c, pc);
    if (b->second_pc == pc) {
        b->second_entry = entry;
        return;
    }
    /* Check all possible copies before filling a newly vacated way. */
    struct ChainTarget *spill = chain_spill(c, pc);
    if (spill->pc == pc) {
        spill->entry = entry;
        return;
    }
    if (!a->first.entry) {
        a->first = (struct ChainTarget){entry, pc};
        return;
    }
    if (!b->second_entry) {
        b->second_pc = pc;
        b->second_entry = entry;
        return;
    }

    /* Try one relocation, never a recursive displacement chain. */
    struct ChainSet *spare = chain_alternate(c, a->first.pc);
    if (spare->second_entry) {
        struct ChainSet *home = chain_slot(c, b->second_pc);
        if (!home->first.entry) {
            home->first = (struct ChainTarget){b->second_entry, b->second_pc};
            b->second_pc = pc;
            b->second_entry = entry;
            return;
        }
        if (!spill->entry) {
            *spill = (struct ChainTarget){entry, pc};
            return;
        }
        /* Both choices and their alternatives are occupied. Retain the
         * bounded WP40d hold per primary and only rotate matching pairs. */
        if (a->hold) {
            --a->hold;
            return;
        }
        a->hold = CHAIN_HOLD;
        /* Rotate a displaced alternate into its own overflow slot
         * only when all three indices match the incoming candidate. */
        if (spare == b && home == a && chain_spill(c, b->second_pc) == spill)
            *spill = (struct ChainTarget){b->second_entry, b->second_pc};
    }
    if (!spare->second_entry || spare == b) {
        spare->second_entry = a->first.entry;
        spare->second_pc = a->first.pc;
    }
    a->first = (struct ChainTarget){entry, pc};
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
#ifdef CM5_FP_LINK
    const struct FPBatch *fp=&ctx->tc_FPBatch;
    unsigned cost=fp->compare_end && fp->expr.end &&
                  fp->expr.end>fp->compare_end ? 1 : 4;
#else
    const unsigned cost=1;
#endif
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
    /* Preserve NZCV and the original budget register. */
    if (cost==4) {
        EMIT(ctx,ubfx(4,3,2,30));
        CHAIN_GUARD(cbz(4,0));
    } else {
        CHAIN_GUARD(cbz(3,0));
    }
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
    /* Probe the second way only on a tag mismatch. All hits must
     * pass the same non-null entry check and update LastPC and x12. */
    uint32_t *hit = ctx->tc_CodePtr;
    EMIT(ctx,
        cbz(4, 0),
        eor_reg(2, pc, pc, LSR, 14),
        eor_reg(2, 2, 2, LSR, 7),
        eor_reg(2, 2, pc, LSR, 24),
        ubfx(2, 2, 1, CHAIN_SET_BITS),
        add64_reg(2, 1, 2, LSL, 5),
        ldr_offset(2, 4, offsetof(struct ChainSet, second_pc)),
        ldr64_offset(2, 5, offsetof(struct ChainSet, second_entry)),
        eor_reg(4, 4, pc, LSL, 0));
    uint32_t *second = ctx->tc_CodePtr;
    EMIT(ctx, cbz(4, 0),
        eor_reg(2, pc, pc, LSR, CHAIN_SPILL_SHIFT),
        ubfx(2, 2, 1, CHAIN_SPILL_BITS),
        add64_reg(2, 1, 2, LSL, 4),
        ldr_offset(2, 4, offsetof(struct ChainCache, overflow[0].pc)),
        ldr64_offset(2, 5, offsetof(struct ChainCache, overflow[0].entry)),
        eor_reg(4, 4, pc, LSL, 0));
    CHAIN_GUARD(cbnz(4, 0));
    *second = cbz(4, ctx->tc_CodePtr - second);
    *hit = cbz(4, ctx->tc_CodePtr - hit);
    CHAIN_GUARD(cbz_64(5, 0));
#undef CHAIN_GUARD
    EMIT(ctx,
        sub_immed(3, 3, cost),
        str_offset(1, 3, offsetof(struct ChainCache, remaining)),
        mov_reg_to_simd(CTX_LAST_PC, pc),
        add64_immed(12, 5, 0),
        br(12));
    for (unsigned i = 0; i < n; i++)
        *guard[i] |= I32((uint32_t)(ctx->tc_CodePtr - guard[i]) << 5);
    EMIT(ctx, bx_lr());
}
