// SPDX-License-Identifier: MIT
#pragma once
#include <exec/execbase.h>
#include <exec/io.h>
#include <exec/errors.h>
#include <proto/exec.h>
#include <utility/tagitem.h>
#include "../../machine/arm/cm5_guest.h"
#define REG(a) (*(volatile ULONG *)(NIC_BASE + (a)))
#define COPY_TO 0x800b0001UL
#define COPY_FROM 0x800b0002UL
typedef struct {
    ULONG format, size;
    UWORD type, subtype;
    const UWORD *commands;
} NSQuery;
#define RAW 128
#define NAME "thea1200.device"
typedef struct {
    struct IORequest io;
    ULONG wire, type;
    UBYTE src[16], dst[16];
    ULONG len;
    APTR data, stats, manage;
} NetReq;
typedef struct {
    ULONG available, supplied, format, level;
    UWORD bits;
    ULONG mtu, bps, hardware;
} Query;
_Static_assert(sizeof(NetReq) == 88 && sizeof(Query) == 30, "unexpected SANA-II packing");
enum {
    QUERY = 9,
    ADDRESS,
    CONFIGURE,
    BROADCAST = 17,
    GLOBAL_STATS = 22,
    EVENT,
    ORPHAN,
    ONLINE,
    OFFLINE
};
static inline void copy(void *d, const void *s, unsigned n) {
    UBYTE *dst = d;
    const UBYTE *src = s;
    while (n--)
        *dst++ = *src++;
}
static inline void read_name(unsigned a, UBYTE *s) {
    for (int i = 0; i < 32; i += 4) {
        ULONG x = REG(a + i);
        copy(s + i, &x, 4);
    }
    s[32] = 0;
}
static inline int submit(unsigned c, const UBYTE *ssid, const UBYTE *pass) {
    // Serialize writers across two concurrently open preference windows.
    Forbid();
    if (REG(COMMAND)) {
        Permit();
        return 0;
    }
    for (unsigned i = 0; i < 96; i += 4) {
        ULONG w = 0;
        copy(&w, i < 32 ? ssid + i : pass + (i - 32), 4);
        REG(SSID + i) = w;
    }
    REG(COMMAND) = c;
    Permit();
    return 1;
}
