/* SPDX-License-Identifier: MPL-2.0 */
#ifndef M060_BOUNDARY_H
#define M060_BOUNDARY_H
/* Leave the identity block before touching any cache. Invalidating
 * the JIT from within a translation could free its own return path.
 * The ordinary dispatcher re-fetches and checks privilege at this PC. */
static inline void m060_emit_boundary(struct TranslatorContext *ctx)
{
    EMIT_FlushPC(ctx);
    uint8_t base=RA_GetCTX(ctx);
    EMIT(ctx, mov_immed_u16(0,1,0),
         str_offset(base,0,__builtin_offsetof(struct M68KState,DispatchRequest)),
         INSN_TO_LE(MARKER_STOP));
}
#endif
