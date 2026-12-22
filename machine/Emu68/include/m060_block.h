/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* All entries are exactly one word, fall through and cannot fault. In
 * particular no EA extensions, privilege changes, division or FP state. */
static inline bool m060_plain(uint16_t op)
{
    if ((op & 0xf100) == 0x7000) return true; /* MOVEQ */
    if ((op & 0xf0f8) == 0x5080) return true; /* ADDQ/SUBQ.L Dn */
    if ((op & 0xf0e0) == 0xe080) return true; /* immediate long shifts/rotates */
    switch (op & 0xf1f8) {
    case 0x1000: case 0x2000: case 0x3000: /* MOVE Dn,Dn */
    case 0x8080: case 0x9080: case 0xb080: /* OR, SUB, CMP */
    case 0xb180: case 0xc080: case 0xd080: /* EOR, AND, ADD */
        return true;
    default:
        return false;
    }
}

enum { M060_MAX_BLOCK = 8 };
static inline unsigned m060_block_limit(uint32_t pc, unsigned depth)
{
    unsigned words = (4096 - (pc & 4095)) / 2;
    if (depth && words > depth) words = depth;
    return words < M060_MAX_BLOCK ? words : M060_MAX_BLOCK;
}

/* First word already fetched through the instruction ATC. The kernel
 * supplies only normal RAM on the same 4 KiB page. */
static inline unsigned m060_extend(uint8_t *image, const uint8_t *ram, unsigned limit)
{
    unsigned i = 1;
    for (; i < limit; ++i) {
        uint8_t hi = ram[2*i], lo = ram[2*i+1];
        if (!m060_plain((hi << 8) | lo)) break;
        image[2*i] = hi;
        image[2*i+1] = lo;
    }
    return i;
}
