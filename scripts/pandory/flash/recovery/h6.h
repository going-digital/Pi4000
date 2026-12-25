// SPDX-License-Identifier: MPL-2.0
#ifndef THEA_H6_H
#define THEA_H6_H
#include <stdint.h>
#include <stdbool.h>

// Backends are deliberately injected. No physical mapping or USB transport.
struct dram_backend {
    void *ctx;
    bool (*ready)(void *ctx); // SRAM execution, rails and clocks verified
    unsigned (*train)(void *ctx, const uint32_t words[27]);
    uint32_t (*read)(void *ctx, uint32_t offset);
    void (*store_ram)(void *ctx, uint32_t offset, uint32_t word);
};
unsigned h6_dram_stage(const struct dram_backend *, const uint32_t words[27]);

struct nfc {
    void *ctx;
    bool (*protected)(void *ctx); // independent hardware WP assertion
    uint32_t (*read)(void *ctx, unsigned reg);
    void (*set)(void *ctx, unsigned reg, uint32_t value);
};
struct raw_page {
    uint8_t bytes[2048+512];
    unsigned valid;
};
bool h6_identify(const struct nfc *);
bool h6_raw_page(const struct nfc *, unsigned block, unsigned page,
                 unsigned spare, struct raw_page *);
#endif
