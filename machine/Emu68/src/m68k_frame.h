/* SPDX-License-Identifier: MPL-2.0
 * Exception entry shared by the kernel register binding and the native tests.
 * Copyright © 2019-2025 Michal Schulz <michalsc@gmx.de>
 */
#ifndef EMU68_M68K_FRAME_H
#define EMU68_M68K_FRAME_H

/* Emu68 keeps RAM in host byte order. 68k frames can be word aligned,
 * including the longword at SP+2. Do not use aligned uint32_t pointers. */
struct __attribute__((packed)) M68kShortFrame {
    uint16_t sr;
    uint32_t pc;
    uint16_t format;
};
_Static_assert(sizeof(struct M68kShortFrame) == 8);

static inline __attribute__((always_inline)) uint32_t
m68k_enter_exception(struct M68KState *ctx, uint32_t sr, uint32_t type, uint32_t first,
                     uint32_t second, uint32_t *pc, uint32_t *sp, uint32_t supervisor,
                     uint32_t *usp, uintptr_t ram)
{
    if (!(sr & SR_S)) {
        *usp = *sp;
        *sp = supervisor;
    }

    unsigned format = type >> 12;
    if (format == 4) {
        /* The emitter passes the instruction PC first and the EA second. */
        *sp -= 8;
        __builtin_memcpy((void *)(ram + *sp), &second, 4);
        __builtin_memcpy((void *)(ram + *sp + 4), &first, 4);
    } else if (format == 2 || format == 3) {
        *sp -= 4;
        __builtin_memcpy((void *)(ram + *sp), &first, 4);
    }

    *sp -= 8;
    volatile struct M68kShortFrame *frame = (void *)(ram + *sp);
    /* The translator stores C and V in reverse order. */
    frame->sr = (sr & ~3u) | ((sr & 1) << 1) | ((sr & 2) >> 1);
    frame->pc = *pc;
    frame->format = type;
#ifdef CM5_68060
    ctx->BUSCR = m060_shadow_locks(ctx->BUSCR);
#endif
    uint32_t vector = ctx->VBR + (type & 0xfff);
    __builtin_memcpy(pc, (void *)(ram + vector), 4);
    return (sr | SR_S) & ~(SR_T0 | SR_T1);
}
#endif
