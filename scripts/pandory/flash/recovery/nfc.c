// SPDX-License-Identifier: MPL-2.0
#include "h6.h"

// Controller-relative offsets. Assumes CS0, RB0, 8-bit, PIO, raw mode.
// No reset, SET FEATURES, NAND output transfer, DMA or generic commands.
enum { CTL=0, ST=4, LOW=0x14, HIGH=0x18, COUNT=0x20, CMD=0x24,
       SECOND=0x28, ECC=0x34, SRAM=0x400 };
enum { DONE=2, BUSY=0x18, RB0=0x100,
       DATA_IN=(1u<<26)|(1u<<21), FIRST=(1u<<22), ADDRESS=(1u<<19),
       CONFIRM=(1u<<24), WAIT_RB=(1u<<23) };

static bool ready(const struct nfc *n)
{
    return n && n->protected && n->read && n->set && n->protected(n->ctx) &&
           n->read(n->ctx, CTL) == 0x101 && !n->read(n->ctx, ECC);
}

static bool poll(const struct nfc *n, unsigned mask, unsigned expected)
{
    for (unsigned i=0; i<10000; ++i) {
        uint32_t s = n->read(n->ctx, ST);
        if (s == UINT32_MAX) return false;
        if ((s & mask) == expected) return true;
    }
    return false;
}

static bool input(const struct nfc *n, bool id, unsigned row, unsigned col,
                  uint8_t *dst, unsigned count)
{
    if (!ready(n) || !poll(n, BUSY|RB0, RB0)) return false;
    n->set(n->ctx, ST, DONE);
    if (!poll(n, DONE, 0)) return false;
    n->set(n->ctx, LOW, (row << 16) | col);
    n->set(n->ctx, HIGH, row >> 16);
    if (!id) n->set(n->ctx, SECOND, 0x30);
    n->set(n->ctx, COUNT, count);
    if (!ready(n)) return false;
    const unsigned cmd = FIRST | ADDRESS | DATA_IN |
                         (id ? 0x90 : CONFIRM | WAIT_RB | (4u << 16));
    n->set(n->ctx, CMD, cmd);
    if (!poll(n, DONE|BUSY|RB0, DONE|RB0) || !ready(n)) return false;
    for (unsigned i=0; i<count; i+=4) {
        uint32_t w = n->read(n->ctx, SRAM+i);
        for (unsigned j=0; j<4; j++) dst[i+j] = (uint8_t)(w >> (8*j));
    }
    n->set(n->ctx, ST, DONE);
    return true;
}

bool h6_identify(const struct nfc *n)
{
    const uint8_t expected[] = {0x98,0xdc,0x91,0x15,0x76,0x16,0x08,0xff};
    uint8_t id[8];
    for (unsigned pass=0; pass<2; pass++) {
        if (!input(n, true, 0, 0, id, 8)) return false;
        for (unsigned i=0; i<8; i++) if (id[i]!=expected[i]) return false;
    }
    return true;
}

bool h6_raw_page(const struct nfc *n, unsigned block, unsigned page,
                 unsigned spare, struct raw_page *out)
{
    if (!out) return false;
    out->valid = 0;
    if (block >= 4096 || page >= 64 || spare > 512 || (spare & 3) || !h6_identify(n))
        return false;
    const unsigned row = block*64 + page;
    uint8_t repeat[1024];
    for (unsigned col=0; col<2048+spare; col+=1024) {
        unsigned len = col < 2048 ? 1024 : spare;
        if (!input(n, false, row, col, out->bytes+col, len) ||
            !input(n, false, row, col, repeat, len)) return false;
        for (unsigned j=0; j<len; j++) if (out->bytes[col+j]!=repeat[j]) return false;
    }
    out->valid = 2048+spare;
    return true;
}
