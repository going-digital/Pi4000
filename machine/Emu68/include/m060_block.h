/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* All entries are exactly one word, fall through and cannot fault. In
 * particular no EA extensions, privilege changes, division or FP state. */
static inline bool m060_plain(uint16_t op, bool baseline)
{
    if ((op & 0xf100) == 0x7000) return true; /* MOVEQ */
    if ((op & 0xf0f8) == 0x5080) return true; /* ADDQ/SUBQ.L Dn */
    if ((op & 0xf0e0) == 0xe080) return true; /* immediate long shifts/rotates */
    if (!baseline) {
        /* Only register-direct forms. Size 3 can instead encode a
         * privileged operation, division or an extension word. */
        if ((op & 0x38)==0 && (op & 0xc0)!=0xc0) {
            switch (op & 0xff00) {
            case 0x4200: case 0x4400: case 0x4600: case 0x4a00:
                return true; /* CLR, NEG, NOT, TST Dn */
            }
            switch (op & 0xf100) {
            case 0x5000: case 0x5100: /* ADDQ, SUBQ */
            case 0x8000: case 0x9000: case 0xb000:
            case 0xb100: case 0xc000: case 0xd000:
                return true; /* Dn to Dn only */
            }
        }
        if ((op & 0xf000)==0xe000 && (op & 0xc0)!=0xc0)
            return true; /* shifts and rotates of Dn */
        if ((op & 0xfff8)==0x4840 || (op & 0xfff8)==0x4880 ||
            (op & 0xfff8)==0x48c0 || (op & 0xfff8)==0x49c0)
            return true; /* SWAP, EXT, EXTB */
    }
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
static inline unsigned m060_extend(uint8_t *image, const uint8_t *ram, unsigned limit, bool baseline)
{
    unsigned i = 1;
    for (; i < limit; ++i) {
        uint8_t hi = ram[2*i], lo = ram[2*i+1];
        if (!m060_plain((hi << 8) | lo, baseline)) break;
        image[2*i] = hi;
        image[2*i+1] = lo;
    }
    return i;
}

static inline bool m060_branch_taken(unsigned condition, unsigned sr)
{
    static const uint16_t masks[8] = {
        0xffff, 0x0505, 0x5555, 0x0f0f, 0x3333, 0x00ff, 0xcc33, 0x0c03
    };
    return ((masks[condition>>1] >> (sr&15)) ^ condition) & 1;
}

static inline bool m060_short_branch(unsigned op)
{
    return (op>>12)==6 && (op>>8)!=0x61 && (op&255) && !(op&1);
}

static inline bool m060_direct_load(unsigned op)
{
    return (op & 0xf1f0) == 0x2010; /* MOVE.L (An)[+],Dn */
}

static inline unsigned m060_guest_sr(unsigned live)
{
    return (live & ~3u) | ((live & 1)<<1) | ((live & 2)>>1);
}

static inline unsigned m060_bucket(uint32_t pc)
{
    return ((pc>>1)^(pc>>13))&4095;
}

/* MOVE with exactly one memory operand. Exclude same-An update aliases
 * so register commit ordering is never ambiguous. */
static inline bool m060_memory_move(unsigned op)
{
    unsigned line=op>>12, src=(op>>3)&7, dst=(op>>6)&7;
    if (!line || line>3) return false;
    bool store=dst>=2;
    unsigned mode=store ? dst : src, reg=store ? src : dst;
    if (mode<2 || mode>5 || reg>1 || (reg && line==1)) return false;
    return !(reg && (mode==3 || mode==4) && (op&7)==((op>>9)&7));
}
