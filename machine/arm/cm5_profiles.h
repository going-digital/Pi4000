/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <string.h>
#include "bm_crypto.h"

/* Byte-only on disk. PMKs are credentials. The checksum detects torn
 * writes, it does not provide encryption or authentication. */
enum { CM5_NETWORKS = 4 };
typedef struct { char ssid[33]; uint8_t pmk[32]; } cm5_profile;
typedef struct {
    uint8_t magic[4], enabled, count;
    cm5_profile network[CM5_NETWORKS];
    uint8_t digest[32];
} cm5_profiles;

static inline void cm5_clear(void *p, size_t n)
{
    volatile uint8_t *s = p;
    while (n--) *s++ = 0;
}

static inline void cm5_seal(cm5_profiles *cfg)
{
    bm_sha256_t sha;
    memcpy(cfg->magic, "P5W1", 4);
    bm_sha256_init(&sha);
    bm_sha256_update(&sha, cfg, sizeof(*cfg) - sizeof(cfg->digest));
    bm_sha256_final(&sha, cfg->digest);
}

static inline int cm5_valid(cm5_profiles *cfg)
{
    if (memcmp(cfg->magic, "P5W1", 4) || cfg->enabled > 1 || cfg->count > CM5_NETWORKS) return 0;
    for (unsigned i = 0; i < cfg->count; ++i) {
        const char *s = cfg->network[i].ssid;
        if (!s[0] || s[32]) return 0;
        for (unsigned j = 0; j < i; ++j)
            if (!strcmp(s, cfg->network[j].ssid)) return 0;
    }
    uint8_t digest[32];
    memcpy(digest, cfg->digest, 32);
    cm5_seal(cfg);
    int ok = !memcmp(cfg->digest, digest, 32);
    memcpy(cfg->digest, digest, 32);
    return ok;
}

static inline int cm5_find(const cm5_profiles *cfg, const char *ssid)
{
    for (unsigned i = 0; i < cfg->count; ++i)
        if (!strcmp(cfg->network[i].ssid, ssid)) return (int)i;
    return -1;
}

static inline int cm5_forget(cm5_profiles *cfg, const char *ssid)
{
    int i = cm5_find(cfg, ssid);
    if (i < 0) return 0;
    --cfg->count;
    for (; i < cfg->count; ++i) cfg->network[i] = cfg->network[i+1];
    cm5_clear(&cfg->network[cfg->count], sizeof(cm5_profile));
    return 1;
}

/* Promote only after association. Failed attempts leave saved keys intact. */
static inline void cm5_remember(cm5_profiles *cfg, const cm5_profile *p)
{
    cm5_forget(cfg, p->ssid);
    if (cfg->count < CM5_NETWORKS) ++cfg->count;
    for (unsigned i = cfg->count-1; i; --i) cfg->network[i] = cfg->network[i-1];
    cfg->network[0] = *p;
    cfg->enabled = 1;
}

static inline void cm5_key_text(const cm5_profile *p, char key[65])
{
    const char *hex = "0123456789abcdef";
    for (unsigned i = 0; i < 32; ++i) {
        key[2*i] = hex[p->pmk[i] >> 4];
        key[2*i+1] = hex[p->pmk[i] & 15];
    }
    key[64] = 0;
}
