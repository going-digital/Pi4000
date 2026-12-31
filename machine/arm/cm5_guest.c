// SPDX-License-Identifier: MIT
// One isolated Ethernet station. Only the lwIP service core touches translations.
#include "cm5_guest.h"
#include <string.h>
typedef uint8_t byte;
typedef uint32_t word;
#define load(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define publish(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
static word get16(const byte *p) { return p[0] * 256u + p[1]; }
static word get32(const byte *p) { return get16(p) * 65536u + get16(p + 2); }
static void put16(byte *p, word x) {
    p[0] = x >> 8;
    p[1] = x;
}
static void put32(byte *p, word x) {
    put16(p, x >> 16);
    put16(p + 2, x);
}
static word sum(const byte *p, unsigned n, word s) {
    while (n >= 2) {
        s += get16(p);
        n -= 2;
        p += 2;
    }
    if (n)
        s += *p * 256;
    while (s >> 16)
        s = (s & 65535) + (s >> 16);
    return s ^ 65535;
}
static const byte guest[] = NIC_MAC, router[] = {2, 0x54, 0x41, 0x12, 0, 2};
enum { GW = 0x0a780001, CLIENT = GW + 1, DEPTH = 16 };
struct frame {
    unsigned len;
    byte data[1520];
};
struct ring {
    word head, tail;
    struct frame slots[DEPTH];
};
// Guest produces TX, service core produces RX. Release the slot only
// after its last word has been copied. Sequence counters wrap unsigned.
static struct ring tx, rx;
static struct frame *reserve(struct ring *q) {
    return q->head - load(&q->tail) < DEPTH ? &q->slots[q->head % DEPTH] : 0;
}
static struct frame *front(struct ring *q) {
    return q->tail != load(&q->head) ? &q->slots[q->tail % DEPTH] : 0;
}
static void commit(struct ring *q, struct frame *f, unsigned n) {
    f->len = n;
    publish(&q->head, q->head + 1);
}
static void pop(struct ring *q) { publish(&q->tail, q->tail + 1); }
static word regs[NIC_LIMIT / 4], command;
static byte name[33], key[65];
word guest_read(unsigned a) {
    if (a % 4 || a >= NIC_LIMIT)
        return 0;
    if (a == ID)
        return NIC_MAGIC;
    if (a == SEND)
        return !!reserve(&tx);
    if (a == COMMAND)
        return load(&command);
    if (a == RECV || (a >= RX && a < RX + 1516)) {
        struct frame *f = front(&rx);
        if (!f)
            return 0;
        if (a == RECV)
            return f->len;
        return a - RX < f->len ? get32(f->data + (a - RX)) : 0;
    }
    return load(&regs[a / 4]);
}
void guest_write(unsigned a, word v) {
    if (a % 4)
        return;
    if (a == RECV) {
        if (front(&rx))
            pop(&rx);
        return;
    }
    if (a == SEND || a < 1516) {
        struct frame *f = reserve(&tx);
        if (!f)
            return;
        if (a != SEND)
            put32(f->data + a, v);
        else if (v >= 14 && v <= FRAME_MAX)
            commit(&tx, f, v);
        return;
    }
    if (load(&command))
        return;
    if (a >= SSID && a < SECRET)
        put32(name + (a - SSID), v);
    if (a >= SECRET && a < SECRET + 64)
        put32(key + (a - SECRET), v);
    if (a == COMMAND && v)
        publish(&command, v);
}
static void set(unsigned a, word v) {
    if (load(&regs[a / 4]) != v) {
        publish(&regs[a / 4], v);
        publish(&regs[GENERATION / 4], regs[GENERATION / 4] + 1);
    }
}
static void string(unsigned a, const char *s) {
    byte buf[32] = {0};
    if (s)
        for (unsigned i = 0; i < 32 && s[i]; i++)
            buf[i] = s[i];
    for (unsigned i = 0; i < 32; i += 4)
        set(a + i, get32(buf + i));
}
void guest_notice(const char *s) { string(NOTICE, s); }
void guest_status(unsigned state, const char *s, unsigned count) {
    set(STATE, state);
    string(CURRENT, s);
    set(AP_COUNT, count > 32 ? 32 : count);
}
void guest_network(unsigned i, const char *s, int db, int channel, const byte *b, int known) {
    if (i >= 32)
        return;
    unsigned a = NETWORKS + i * STRIDE;
    string(a, s);
    set(a + 32, db);
    set(a + 36, channel);
    set(a + 40, get32(b));
    set(a + 44, get16(b + 4) * 65536u + !!known);
}
static word host, dns, now;
static void deliver(const byte *p, unsigned n, unsigned type) {
    struct frame *f = reserve(&rx);
    if (!f || n > 1500)
        return;
    byte *d = f->data;
    memcpy(d, guest, 6);
    memcpy(d + 6, router, 6);
    put16(d + 12, type);
    memcpy(d + 14, p, n);
    memset(d + 14 + n, 0, 3);
    commit(&rx, f, 14 + n);
}
static word check(byte *p, unsigned n) {
    return sum(p + 20, n - 20,
               p[9] == 1
                   ? 0
                   : get16(p + 12) + get16(p + 14) + get16(p + 16) + get16(p + 18) + p[9] + n - 20);
}
static void finish(byte *p, unsigned n) {
    unsigned c = p[9] == 1 ? 22 : p[9] == 6 ? 36 : 26;
    put16(p + 10, 0);
    put16(p + 10, sum(p, 20, 0));
    put16(p + c, 0);
    word v = check(p, n);
    put16(p + c, v ? v : 65535);
}
// This private segment has only one fixed lease. The DNS address is
// virtual so lease changes on the external interface do not affect it.
static void dhcp(byte *p, unsigned n) {
    if (n < 269 || get16(p + 20) != 68 || p[28] != 1 || p[29] != 1 || p[30] != 6 ||
        memcmp(p + 56, guest, 6) || get32(p + 264) != 0x63825363)
        return;
    unsigned kind = 0;
    for (unsigned i = 268; i < n;) {
        unsigned code = p[i++];
        if (code == 255)
            break;
        if (!code)
            continue;
        if (i >= n)
            return;
        unsigned l = p[i++];
        if (l > n - i)
            return;
        if (code == 53 && l == 1)
            kind = p[i];
        if (code == 54 && l == 4 && get32(p + i) != GW)
            return;
        i += l;
    }
    if (kind != 1 && kind != 3)
        return;
    byte reply[328] = {0x45, 0, 1, 72, 0, 0, 0, 0, 64, 17};
    put32(reply + 12, GW);
    put32(reply + 16, 0xffffffff);
    put16(reply + 20, 67);
    put16(reply + 22, 68);
    put16(reply + 24, 308);
    memcpy(reply + 28, p + 28, 12);
    reply[28] = 2;
    put32(reply + 44, CLIENT);
    put32(reply + 48, GW);
    memcpy(reply + 56, guest, 6);
    put32(reply + 264, 0x63825363);
    byte opts[] = {53,  1,   kind == 1 ? 2 : 5,
                   54,  4,   10,
                   120, 0,   1,
                   51,  4,   0,
                   0,   14,  16,
                   1,   4,   255,
                   255, 255, 0,
                   3,   4,   10,
                   120, 0,   1,
                   6,   4,   10,
                   120, 0,   1,
                   255};
    memcpy(reply + 268, opts, sizeof opts);
    finish(reply, sizeof reply);
    deliver(reply, sizeof reply, 2048);
}
// Reserve a separate range below lwIP dynamic ports. Reverse traffic
// must match the original peer, protocol and remote port as well.
static struct mapping {
    word peer, stamp;
    unsigned local, remote, proto, proxy;
} map[128];
#define PORT 41000
static int active(struct mapping *m) {
    return m->proto && now - m->stamp < (m->proto == 6 ? 600000u : 60000u);
}
static int valid(byte *p, unsigned len) {
    if (len < 28 || p[0] != 0x45 || get16(p + 2) != len || (get16(p + 6) & 0x3fff) || sum(p, 20, 0))
        return 0;
    if (p[9] == 6) {
        if (len < 40)
            return 0;
        unsigned h = (p[32] >> 4) * 4;
        if (h < 20 || h > len - 20)
            return 0;
    } else if (p[9] == 17) {
        if (get16(p + 24) != len - 20)
            return 0;
        if (!get16(p + 26))
            return 1;
    } else if (p[9] != 1)
        return 0;
    return !check(p, len);
}
static void outbound(byte *d, unsigned len, guest_output out) {
    if (memcmp(d + 6, guest, 6))
        return;
    byte *p = d + 14;
    if (get16(d + 12) == 2054 && len >= 42 && get32(p) == 0x10800 && get32(p + 4) == 0x6040001 &&
        get32(p + 24) == GW) {
        put16(p + 6, 2);
        memcpy(p + 18, p + 8, 10);
        memcpy(p + 8, router, 6);
        put32(p + 14, GW);
        deliver(p, 28, 2054);
        return;
    }
    if (get16(d + 12) != 2048 || len < 42)
        return;
    unsigned n = get16(p + 2);
    if (n > len - 14 || !valid(p, n))
        return;
    if (p[9] == 17 && get16(p + 22) == 67) {
        dhcp(p, n);
        return;
    }
    if (get32(p + 12) != CLIENT)
        return;
    word target = get32(p + 16);
    int echo = p[9] == 1;
    if (echo && get16(p + 20) != 2048)
        return;
    if (target == GW && echo) {
        put32(p + 12, GW);
        put32(p + 16, CLIENT);
        p[20] = 0;
        finish(p, n);
        deliver(p, n, 2048);
        return;
    }
    unsigned remote = echo ? 0 : get16(p + 22), local = get16(p + (echo ? 24 : 20));
    int proxy = target == GW && remote == 53;
    if (proxy)
        target = dns;
    if (!host || !target || target == host || target >= 0xe0000000 || (target >> 24) == 127 ||
        (target >> 8) == (GW >> 8) || p[8] <= 1)
        return;
    int slot = -1;
    for (int i = 0; i < 128; i++) {
        struct mapping *m = map + i;
        if (!active(m)) {
            if (slot < 0)
                slot = i;
            continue;
        }
        if (m->proto == p[9] && m->peer == target && m->local == local && m->remote == remote &&
            m->proxy == (unsigned)proxy) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return;
    map[slot] = (struct mapping){target, now, local, remote, p[9], proxy};
    put32(p + 12, host);
    put32(p + 16, target);
    put16(p + (echo ? 24 : 20), PORT + slot);
    p[8]--;
    finish(p, n);
    out(p, n);
}
int guest_input(const byte *d, unsigned len) {
    if (!host || len < 42 || get16(d + 12) != 2048 || get32(d + 30) != host)
        return 0;
    unsigned n = get16(d + 16);
    if (n > 1500 || n > len - 14 || n < 28)
        return 0;
    int echo = d[23] == 1;
    unsigned i = get16(d + (echo ? 38 : 36)) - PORT;
    if (i >= 128)
        return 0;
    struct mapping *m = map + i;
    if (!active(m) || m->peer != get32(d + 26) || m->proto != d[23] ||
        get16(d + 34) != (echo ? 0 : m->remote))
        return 0;
    static byte buf[1500];
    memcpy(buf, d + 14, n);
    if (!valid(buf, n) || buf[8] <= 1)
        return 1;
    if (m->proxy)
        put32(buf + 12, GW);
    put32(buf + 16, CLIENT);
    put16(buf + (echo ? 24 : 22), m->local);
    buf[8]--;
    finish(buf, n);
    m->stamp = now;
    deliver(buf, n, 2048);
    return 1;
}
void guest_poll(word ms, word ip, word server, guest_output out, guest_control ctl) {
    now = ms;
    if (host != ip || dns != server)
        memset(map, 0, sizeof map);
    host = ip;
    dns = server;
    unsigned c = load(&command);
    if (c) {
        key[63] = 0;
        int ok = ctl(c, (char *)name, (char *)key);
        for (unsigned i = 0; i < sizeof key; i++)
            ((volatile byte *)key)[i] = 0;
        set(RESULT, ok);
        publish(&command, 0);
    }
    for (int i = 0; i < DEPTH; i++) {
        struct frame *f = front(&tx);
        if (!f)
            break;
        outbound(f->data, f->len, out);
        pop(&tx);
    }
}
