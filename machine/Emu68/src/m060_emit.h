/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_arm.h"
/* Replace data accesses in place so conditional branches and exit fixups
 * keep their offsets. Each out-of-line stub preserves the block's LR. */
static inline unsigned m060_route(uint32_t *code, unsigned words, unsigned capacity,
                                  uintptr_t service)
{
    unsigned next = words;
    if (words > capacity) return 0;
    for (unsigned i = 0; i < words; ++i) {
        uint32_t op = I32(code[i]);
        if (!m060_memory_op(op)) continue;
        if (!m060_supported(op) || capacity-next < 10) return 0;
        code[i] = b(next-i);
        code[next++] = stp64_preindex(31, 0, 30, -16);
        code[next++] = mov_immed_u16(0, op & 65535, 0);
        code[next++] = movk_immed_u16(0, op >> 16, 1);
        code[next++] = mov64_immed_u16(30, service & 65535, 0);
        for (unsigned j = 1; j <= 3; j++)
            code[next++] = movk64_immed_u16(30, (service >> (16*j)) & 65535, j);
        code[next++] = blr(30);
        code[next++] = ldp64_postindex(31, 0, 30, 16);
        code[next] = b((i+1-next) & 0x3ffffff);
        ++next;
    }
    return next;
}
