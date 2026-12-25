// SPDX-License-Identifier: MPL-2.0
#include "h6.h"

// Captured Boot0 +0x6380. Units are MiB. Restrict shifts before use.
static unsigned capacity(const uint32_t *p)
{
    unsigned a = p[4], b = p[5];
    unsigned bits = (a & 15) + ((a >> 4) & 255) + ((a >> 12) & 3)
                  + ((a >> 14) & 3) + ((b >> 12) & 15);
    unsigned adjust = (b & 15) ? 19 : 18;
    if (b >> 31) return (b >> 16) & 32767;
    return bits >= adjust && bits - adjust < 12 ? 1u << (bits - adjust) : 0;
}

// Consumes only a privately verified parameter table. This is an early
// stage contract, not an implementation of the PMIC or PHY trainer.
unsigned h6_dram_stage(const struct dram_backend *d, const uint32_t p[27])
{
    if (!d || !d->ready || !d->train || !d->read || !d->store_ram || !p ||
        p[0] != 924 || p[1] != 3 || p[2] != 0x3b3bfb || p[3] != 0x31 ||
        p[4] != 0x30ea || p[5] != 0x02000000 || p[26] != 0x80006003 ||
        capacity(p) != 512 || !d->ready(d->ctx) || d->train(d->ctx, p) != 512)
        return 0;

    // Backend must reserve these scratch words before supplying ready().
    // Check power-of-two aliasing and data paths, restoring on all exits.
    uint32_t offsets[29] = {0}, saved[29];
    unsigned n = 1;
    for (unsigned bit = 2; bit < 29; ++bit) offsets[n++] = 1u << bit;
    offsets[n++] = (512u << 20) - 4;
    for (unsigned i = 0; i < n; i++) saved[i] = d->read(d->ctx, offsets[i]);
    bool ok = true;
    for (unsigned pass = 0; pass < 2 && ok; pass++) {
        uint32_t seed = pass ? 0x55555555 : 0xaaaaaaaa;
        for (unsigned i = 0; i < n; i++)
            d->store_ram(d->ctx, offsets[i], seed ^ offsets[i]);
        for (unsigned i = 0; i < n; i++)
            if (d->read(d->ctx, offsets[i]) != (seed ^ offsets[i])) ok = false;
    }
    for (unsigned i = n; i--;) d->store_ram(d->ctx, offsets[i], saved[i]);
    for (unsigned i = 0; i < n; i++)
        if (d->read(d->ctx, offsets[i]) != saved[i]) ok = false;
    return ok ? 512 : 0;
}
