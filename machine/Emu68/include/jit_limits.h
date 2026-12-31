/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdint.h>

/* Keep short exit fixups within the positive TBZ range. Leave room for
 * the largest emitter, register spills, final return and end marker. */
enum { JIT_STAGE_WORDS = 8192, JIT_TAIL_WORDS = 4096 };

static inline int jit_can_continue(uintptr_t left, uintptr_t exits)
{
    return left > exits && left - exits > JIT_TAIL_WORDS;
}

static inline int jit_needs_fingerprint(uint32_t pc, uint32_t high)
{
    return !(pc & 1) && high > pc && high - pc > 8;
}
