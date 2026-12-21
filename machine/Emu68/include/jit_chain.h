/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>
#include <stddef.h>

/* Single CPU writer. Only the normal quick dispatcher may publish a target.
 * A collision discards a hint, never the underlying translation. */
enum { CHAIN_BITS = 8, CHAIN_COUNT = 1 << CHAIN_BITS, CHAIN_HOPS = 8 };
struct ChainTarget { uintptr_t entry; uint32_t pc; };
struct ChainCache {
    struct ChainTarget slot[CHAIN_COUNT];
    volatile uint32_t *request;
    uint32_t seen, remaining;
};
_Static_assert(sizeof(struct ChainTarget) == 16, "A64 chain slot stride");

static inline struct ChainTarget *chain_slot(struct ChainCache *c, uint32_t pc)
{
    /* Fold high address bits so code aligned to 512 bytes can coexist. */
    return &c->slot[((pc ^ (pc >> CHAIN_BITS)) >> 1) & (CHAIN_COUNT - 1)];
}

static inline void chain_clear(struct ChainCache *c)
{
    c->remaining = 0;
    for (unsigned i = 0; i < CHAIN_COUNT; i++) c->slot[i].entry = 0;
}

static inline void chain_drop(struct ChainCache *c, uint32_t pc)
{
    chain_slot(c, pc)->entry = 0;
}

static inline void chain_publish(struct ChainCache *c, uint32_t pc, uintptr_t entry)
{
    if (!pc || (pc & 1) || !entry) return;
    *chain_slot(c, pc) = (struct ChainTarget){entry, pc};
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
        eor_reg(2, pc, pc, LSR, CHAIN_BITS),
        ubfx(2, 2, 1, CHAIN_BITS),
        add64_reg(2, 1, 2, LSL, 4),
        ldr_offset(2, 4, offsetof(struct ChainTarget, pc)),
        ldr64_offset(2, 5, offsetof(struct ChainTarget, entry)),
        eor_reg(4, 4, pc, LSL, 0));
    CHAIN_GUARD(cbnz(4, 0));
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
