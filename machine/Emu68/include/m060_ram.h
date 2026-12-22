/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The kernel maps the guest system RAM blocks at EL1. Their bounds
 * already exclude the relocated kernel and framebuffer reservations.
 * In particular, Exec's MemList can include the upper bank above Z3. */
static inline bool m060_system_ram(const struct MemoryBlock *blocks, uint32_t addr)
{
    if (addr < 0x01000000 || addr >= 0x80000000) return false;
    for (const struct MemoryBlock *b = blocks; b && (b->mb_Base || b->mb_Size); ++b)
        if (addr >= b->mb_Base && addr - b->mb_Base < b->mb_Size)
            return true;
    return false;
}
