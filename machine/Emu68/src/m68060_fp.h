/* SPDX-License-Identifier: MPL-2.0 */
static inline void EMIT_RequireSupervisor060(struct TranslatorContext *ctx)
{
    EMIT_FlushPC(ctx);
    uint8_t cc = RA_ModifyCC(ctx);
    uint32_t *ok = ctx->tc_CodePtr++;
    EMIT_Exception(ctx, VECTOR_PRIVILEGE_VIOLATION, 0);
    EMIT_LocalExit(ctx, 1);
    *ok = tbnz(cc, SRB_S, ctx->tc_CodePtr - ok);
}

static inline void EMIT_CheckDFP(struct TranslatorContext *ctx, uint16_t opcode)
{
    /* MOVEC ends the trace. Check the live state once at the first FP
       operation, even when the translation predates a PCR change. */
    if (!ctx->tc_CheckedDFP) {
        ctx->tc_CheckedDFP = 1;
        EMIT_FlushPC(ctx);
        uint8_t base = RA_GetCTX(ctx);
        uint8_t tmp = RA_AllocARMRegister(ctx);
        /* A PCR write or FRESTORE invalidates FPActive. Save/restore
           must check DFP directly since FSAVE preserves a NULL frame. */
        int arithmetic = (opcode & 0xff80) != 0xf300;
        unsigned pcr = __builtin_offsetof(struct M68KState, PCR);
        unsigned active = __builtin_offsetof(struct M68KState, FPActive);
        if (arithmetic) {
            ctx->tc_IdleFP = 1;
            EMIT(ctx, ldr_offset(base, tmp, active), cbz(tmp, 0));
        } else {
            EMIT(ctx, ldr_offset(base, tmp, pcr),
                ubfx(tmp, tmp, M060_DFP_BIT, 1), cbnz(tmp, 0));
        }
        uint32_t *cold = ctx->tc_CodePtr;
        if (arithmetic)
            EMIT(ctx, ldr_offset(base, tmp, pcr), tbz(tmp, M060_DFP_BIT, 0));
        RA_FreeARMRegister(ctx, tmp);
        int had_cc = RA_IsCCLoaded();
        EMIT_FPTrap(ctx, opcode, 4);
        /* Keep a cold-path-only SR load out of the enabled path. */
        if (!had_cc)
            RA_FlushCC(ctx);
        EMIT_LocalExit(ctx, 1);
        if (arithmetic) {
            /* On first use, set IDLE once. The exception path returns
               before reaching this sequence. The last branch is relocated. */
            cold[1] = tbz(tmp, M060_DFP_BIT, ctx->tc_CodePtr - (cold + 1));
            /* A previous arithmetic exit or FRESTORE left EXCP pending.
             * Deliver before executing this FP instruction. FSAVE is
             * deliberately exempt so a handler can consume the frame. */
            EMIT(ctx, ldr_offset(base, tmp, __builtin_offsetof(struct M68KState, FPFrame)));
            uint32_t *idle = ctx->tc_CodePtr++;
            EMIT(ctx, ldr_offset(base, tmp, __builtin_offsetof(struct M68KState, FPException)),
                 ubfx(tmp, tmp, 0, 3), lsl(tmp, tmp, 2), add_immed(tmp, tmp, 48 * 4));
            /* tmp was released for the DFP path. Pass the vector in w1
             * before allocating the saved SR register. */
            EMIT(ctx, mov_reg(1, tmp));
            EMIT_PendingFP(ctx, 1, 0xff);
            if (!had_cc)
                RA_FlushCC(ctx);
            EMIT_LocalExit(ctx, 0);
            *idle = tbz(tmp, 15, ctx->tc_CodePtr - idle);
            EMIT(ctx, mov_immed_u16(tmp, 0x6000, 0),
                str_offset(base, tmp, __builtin_offsetof(struct M68KState, FPFrame)),
                str_offset(base, tmp, active), b(1));
        }
        unsigned count = ctx->tc_CodePtr - cold;
        struct ExitBlock *exit = tlsf_malloc(tlsf, sizeof(*exit) + count * sizeof(*cold));
        if (exit) {
            exit->eb_Type = MARKER_EXIT_BLOCK;
            exit->eb_InstructionCount = count;
            exit->eb_FixupLocation = cold - 1;
            exit->eb_FixupType = arithmetic ? FIXUP_FP_RESUME : FIXUP_BCC;
            for (unsigned i = 0; i < count; ++i)
                exit->eb_ARMCode[i] = cold[i];
            ADDTAIL(ctx->tc_Exits, &exit->eb_Node);
            ctx->tc_PendingWords += count;
            ctx->tc_CodePtr = cold;
        } else {
            /* No scratch allocation available. Keep the exit inline. */
            cold[-1] = arithmetic ? cbnz(tmp, count + 1) : cbz(tmp, count + 1);
        }
    }
    if ((opcode & 0xff80) == 0xf300) {
        /* FSAVE does not transition NULL to IDLE. FRESTORE may reset it. */
        if (opcode & 0x40)
            ctx->tc_CheckedDFP = ctx->tc_IdleFP = 0;
        EMIT_RequireSupervisor060(ctx);
    } else if (!ctx->tc_IdleFP) {
        ctx->tc_IdleFP = 1;
        uint8_t base = RA_GetCTX(ctx);
        uint8_t tmp = RA_AllocARMRegister(ctx);
        EMIT(ctx, mov_immed_u16(tmp, 0x6000, 0),
            str_offset(base, tmp, __builtin_offsetof(struct M68KState, FPFrame)),
            str_offset(base, tmp, __builtin_offsetof(struct M68KState, FPActive)));
        RA_FreeARMRegister(ctx, tmp);
    }
}
