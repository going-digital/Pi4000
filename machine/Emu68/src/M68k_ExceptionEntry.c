/*
    Copyright © 2019-2025 Michal Schulz <michal.schulz@gmx.de>
    https://github.com/michalsc

    This Source Code Form is subject to the terms of the
    Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed
    with this file, You can obtain one at http://mozilla.org/MPL/2.0/.
*/

#include <stdint.h>
#include <A64.h>
#include <M68k.h>
#include <support.h>
#include "m68k_frame.h"

#ifdef CM5_MMU_KERNEL
#include "m060_runtime.h"
#endif

static inline struct M68KState *getCTX()
{
    struct M68KState *ctx;
    __asm__ volatile("mov %0, "CTX_POINTER_ASM:"=r"(ctx));
    return ctx;
}

/*
    type_and_format: 16 bit value. Bits 0..11 - exception type, bits 15..12 - exception format
*/
uint32_t M68K_Exception(uint32_t M68k_SR, uint32_t type_and_format, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t ea, uint32_t fault)
{
#ifdef CM5_MMU_KERNEL
    if (unlikely(m060_running)) {
        /* The dispatcher saves the live PC and registers before stacking. */
        m060_live.exception = type_and_format;
        m060_live.first = ea;
        m060_live.second = fault;
        return M68k_SR;
    }
#endif
    /* The translated caller owns w18 and w29. They are fixed registers
     * for this translation unit, outside the ordinary C calling convention. */
    uint32_t pc, sp, supervisor = 0, usp = 0;
    __asm__ volatile("mov %w0, w18\n\tmov %w1, w29" : "=r"(pc), "=r"(sp));
    if (!(M68k_SR & SR_S)) {
        if (M68k_SR & SR_M)
            __asm__ volatile("mov %w0, " REG_MSP_ASM : "=r"(supervisor));
        else
            __asm__ volatile("mov %w0, " REG_ISP_ASM : "=r"(supervisor));
    }
    uint32_t next = m68k_enter_exception(getCTX(), M68k_SR, type_and_format, ea, fault,
                                         &pc, &sp, supervisor, &usp, 0);
    if (!(M68k_SR & SR_S))
        __asm__ volatile("mov " REG_USP_ASM ", %w0" : : "r"(usp));
    __asm__ volatile("mov w18, %w0\n\tmov w29, %w1" : : "r"(pc), "r"(sp) : "memory");
    return next;
}
