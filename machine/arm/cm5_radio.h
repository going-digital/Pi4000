/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
#include <string.h>

static inline unsigned cm5_le16(const uint8_t *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

/* RSN selectors for WPA2 Personal with CCMP. A transition network
 * qualifies only if it also offers PSK without mandatory PMF. */
static inline int cm5_suite(const uint8_t *p, unsigned type)
{
    return !p[0] && p[1] == 0x0f && p[2] == 0xac && p[3] == type;
}

static inline int cm5_personal(const uint8_t *rsn, unsigned n)
{
    if (n < 20 || rsn[0] != 48 || rsn[1]+2u != n || cm5_le16(rsn+2) != 1 ||
        !cm5_suite(rsn+4, 4)) return 0;
    unsigned off = 8;
    for (unsigned field=0; field<2; ++field) {
        if (n-off < 2) return 0;
        unsigned count = cm5_le16(rsn+off);
        off += 2;
        if (count > (n-off)/4) return 0;
        int found = 0;
        for (unsigned i=0; i<count; ++i, off+=4)
            found |= cm5_suite(rsn+off, field ? 2 : 4);
        if (!found) return 0;
    }
    return n == off || (n-off >= 2 && !(rsn[off] & 0x40));
}

/* The supplied NVRAM contains one example MAC for every board. Substitute
 * only that active line in the in-memory copy, leaving overrides intact. */
static inline int cm5_nvram_mac(uint8_t *text, unsigned n, const uint8_t address[6])
{
    static const char example[] = "macaddr=b8:27:eb:74:f2:6c";
    static const char hex[] = "0123456789abcdef";
    unsigned len = sizeof example - 1;
    for (unsigned i=0; i+len<=n; ++i) {
        if (i && text[i-1]!='\n' && text[i-1]!='\r') continue;
        if (memcmp(text+i,example,len)) continue;
        if (i+len<n && text[i+len]!='\r' && text[i+len]!='\n') continue;
        for (unsigned j=0;j<6;j++) {
            text[i+8+j*3]=hex[address[j]>>4];
            text[i+9+j*3]=hex[address[j]&15];
        }
        return 1;
    }
    return 0;
}
