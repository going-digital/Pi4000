#include <stdint.h>
#include <stdarg.h>
/*
    Copyright © 2020 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#include "support.h"
#include "M68k.h"
#include "RegisterAllocator.h"

static void emit_frame(struct TranslatorContext *ctx, uint16_t exception,
                       uint8_t format, uint32_t ea, uint32_t fault, uint8_t ea_reg, uint8_t vector_reg)
{
    uint8_t sr = RA_ModifyCC(ctx);
    if (vector_reg != 0xff)
        EMIT(ctx, mov_reg(1, vector_reg));
    else
        EMIT(ctx, mov_immed_u16(1, (format << 12) | (exception & 0x0fff), 0));

    /* Maintain 16-byte SP alignment across the AArch64 call. The
     * guest stack is constructed separately by M68K_Exception. */
    if (format == 4)
    {
        if (ea_reg == 0xff) EMIT_LoadImmediate(ctx, 0, fault);
        else EMIT(ctx, mov_reg(0, ea_reg));
        EMIT_LoadImmediate(ctx, 2, ea);
        EMIT(ctx, str64_offset_preindex(31, 30, -16), stp64_preindex(31, 2, 0, -16));
    }
    else if (format == 2 || format == 3)
    {
        if (ea_reg == 0xff) EMIT_LoadImmediate(ctx, 0, ea);
        else EMIT(ctx, mov_reg(0, ea_reg));
        EMIT(ctx, stp64_preindex(31, 0, 30, -16));
    }
    else
        EMIT(ctx, str64_offset_preindex(31, 30, -16));

    extern void M68K_Exception();
    uint32_t val = (uintptr_t)M68K_Exception;

    EMIT(ctx,
        mov_reg(0, sr),
        mov_immed_u16(2, val & 0xffff, 0),
        movk_immed_u16(2, val >> 16, 1),
        orr64_immed(2, 2, 25, 25, 1),
        blr(2),
        mov_reg(sr, 0)
    );

    if (format == 2 || format == 3)
    {
        EMIT(ctx,
            ldr64_offset(31, 30, 8),
            add64_immed(31, 31, 16)
        );
    }
    else if (format == 4)
    {
        EMIT(ctx,
            ldr64_offset(31, 30, 16),
            add64_immed(31, 31, 32)
        );
    }
    else
    {
        EMIT(ctx, ldr64_offset_postindex(31, 30, 16));
    }
}

void EMIT_Exception(struct TranslatorContext *ctx, uint16_t exception, unsigned format, ...)
{
    va_list args;
    va_start(args, format);
    uint32_t fault = format == 4 ? va_arg(args, uint32_t) : 0;
    uint32_t ea = format >= 2 && format <= 4 ? va_arg(args, uint32_t) : 0;
    va_end(args);
    emit_frame(ctx, exception, format, ea, fault, 0xff, 0xff);
}

#ifdef CM5_68060
void EMIT_PendingFP(struct TranslatorContext *ctx, uint8_t offset, uint8_t ea)
{
    emit_frame(ctx, 0, ea == 0xff ? 0 : 3, 0, 0, ea, offset);
}

void EMIT_RegisterFrame(struct TranslatorContext *ctx, uint16_t vector, uint8_t format, uint8_t ea_reg, uint32_t pc)
{
    /* Format 4 uses +8 for operand EA and +12 for the faulting PC. */
    emit_frame(ctx, vector, format, pc, 0, ea_reg, 0xff);
}
#endif
