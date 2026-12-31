// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include "../machine/arm/cm5_guest.c"

static byte wire[1518], frame[1518];
static unsigned sent;
enum { HOST = 0xc000022a, PEER = 0xc6336401, RESOLVER = 0xc0000235 };
static void capture(const byte *p, unsigned len) {
    assert(valid((byte *)p, len));
    assert(get32(p + 12) == HOST);
    memcpy(wire + 14, p, len);
    put16(wire + 12, 2048);
    sent++;
}
static int control(unsigned c, const char *s, const char *k) {
    return c == SAVE && !strcmp(s, "Test") && !strcmp(k, "12345678");
}
static void poll_net(void) { guest_poll(100, HOST, RESOLVER, capture, control); }
static void send_frame(unsigned n) {
    assert(guest_read(SEND));
    for (unsigned i = 0; i < n; i += 4)
        guest_write(i, get32(frame + i));
    guest_write(SEND, n);
    poll_net();
}
static void roundtrip(unsigned proto, int proxy) {
    unsigned n = proto == 6 ? 41 : 29;
    unsigned dest = proxy ? GW : PEER;
    unsigned remote = proxy ? 53 : 443;
    byte *p = frame + 14;
    memset(frame, 0, sizeof frame);
    memcpy(frame, router, 6);
    memcpy(frame + 6, guest, 6);
    put16(frame + 12, 2048);
    p[0] = 0x45;
    p[8] = 64;
    p[9] = proto;
    put16(p + 2, n);
    put32(p + 12, CLIENT);
    put32(p + 16, dest);
    if (proto == 1) {
        p[20] = 8;
        put16(p + 24, 1234);
    } else {
        put16(p + 20, 1234);
        put16(p + 22, remote);
        if (proto == 17)
            put16(p + 24, n - 20);
        else
            p[32] = 0x50;
    }
    p[n - 1] = 42;
    finish(p, n);
    sent = 0;
    p[10] ^= 1;
    send_frame(n + 14);
    assert(!sent);
    p[10] ^= 1;
    send_frame(n + 14);
    assert(sent == 1);
    byte *r = wire + 14;
    assert(get32(r + 16) == (proxy ? RESOLVER : PEER));
    word mapped = get16(r + (proto == 1 ? 24 : 20));
    assert(mapped >= PORT && mapped < PORT + 128);
    put32(r + 16, HOST);
    if (proto == 1)
        r[20] = 0;
    else {
        put16(r + 20, remote);
        put16(r + 22, mapped);
    }
    put32(r + 12, PEER + 1);
    finish(r, n);
    assert(!guest_input(wire, n + 14));
    put32(r + 12, proxy ? RESOLVER : PEER);
    finish(r, n);
    r[10] ^= 1;
    assert(guest_input(wire, n + 14) && !guest_read(RECV));
    r[10] ^= 1;
    assert(guest_input(wire, n + 14));
    assert(guest_read(RECV) == n + 14);
    for (unsigned i = 0; i < n + 14; i += 4)
        put32(frame + i, guest_read(RX + i));
    assert(valid(p, n) && get32(p + 12) == dest && get32(p + 16) == CLIENT);
    assert(get16(p + (proto == 1 ? 24 : 22)) == 1234 && p[n - 1] == 42);
    guest_write(RECV, 0);
    guest_poll(101, 0, 0, capture, control);
    poll_net();
    assert(!guest_input(wire, n + 14));
}
int main(void) {
    guest_write(SSID, 0x54657374);
    guest_write(SECRET, 0x31323334);
    guest_write(SECRET + 4, 0x35363738);
    guest_write(COMMAND, SAVE);
    guest_write(SECRET, 0);
    assert(guest_read(COMMAND) == SAVE && !guest_read(SECRET));
    poll_net();
    assert(guest_read(RESULT) && !guest_read(COMMAND));
    for (unsigned i = 0; i < sizeof key; i++)
        assert(!key[i]);
    for (int i = 0; i < 4; i++) {
        roundtrip(1, 0);
        roundtrip(6, 0);
        roundtrip(17, 0);
        roundtrip(17, 1);
        roundtrip(6, 1);
    }
    guest_write(SEND, 1515);
    guest_write(SEND, 13);
    for (int i = 0; i < DEPTH; i++) {
        assert(guest_read(SEND));
        guest_write(SEND, 14);
    }
    assert(!guest_read(SEND));
    poll_net();
    assert(guest_read(SEND));
    puts("Guest queues, credential clearing, ICMP, TCP, UDP, DNS and link reset passed");
}
