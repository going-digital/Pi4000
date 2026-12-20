/* SPDX-License-Identifier: MPL-2.0 */
static inline void EMIT_CheckDFP(struct TranslatorContext *ctx, uint16_t opcode)
{
    /* MOVEC ends the unit. Check the live PCR at the first FP operation
       on this trace, even when the translation predates a PCR change. */
    if (!ctx->tc_CheckedDFP) {
        ctx->tc_CheckedDFP = 1;
        EMIT_FlushPC(ctx);
        int had_cc = RA_IsCCLoaded();
        uint8_t base = RA_GetCTX(ctx);
        uint8_t tmp = RA_AllocARMRegister(ctx);
        EMIT(ctx, ldr_offset(base, tmp, __builtin_offsetof(struct M68KState, PCR)));
        uint32_t *enabled = ctx->tc_CodePtr++;
        RA_FreeARMRegister(ctx, tmp);
        unsigned bytes = 2 * M68K_GetINSNLength(ctx->tc_M68kCodePtr);
        EMIT(ctx, add_immed(REG_PC, REG_PC, bytes));
        /* Format 4: next PC, zero EA (memory EA not modelled), fault PC. */
        EMIT_Exception(ctx, VECTOR_LINE_F, 4, (uint32_t)0,
            (uint32_t)(uintptr_t)ctx->tc_M68kCodePtr);
        /* Keep a cold-path-only SR load out of the enabled path. */
        if (!had_cc)
            RA_FlushCC(ctx);
        EMIT_LocalExit(ctx, 1);
        *enabled = tbz(tmp, M060_DFP_BIT, ctx->tc_CodePtr - enabled);
    }
    if ((opcode & 0xff80) == 0xf300) {
        /* FSAVE does not transition NULL to IDLE. FRESTORE may reset it. */
        if (opcode & 0x40)
            ctx->tc_IdleFP = 0;
        EMIT_FlushPC(ctx);
        uint8_t cc = RA_ModifyCC(ctx);
        uint32_t *ok = ctx->tc_CodePtr++;
        EMIT_Exception(ctx, VECTOR_PRIVILEGE_VIOLATION, 0);
        EMIT_LocalExit(ctx, 1);
        *ok = tbnz(cc, SRB_S, ctx->tc_CodePtr - ok);
    } else if (!ctx->tc_IdleFP) {
        ctx->tc_IdleFP = 1;
        uint8_t base = RA_GetCTX(ctx);
        uint8_t tmp = RA_AllocARMRegister(ctx);
        EMIT(ctx, mov_immed_u16(tmp, 0x6000, 0),
            str_offset(base, tmp, __builtin_offsetof(struct M68KState, FPFrame)));
        RA_FreeARMRegister(ctx, tmp);
    }
}
