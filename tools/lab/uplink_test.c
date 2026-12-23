// SPDX-License-Identifier: MIT
// Real host sockets, private loopback only. Exercise the same memory-mapped
// transport as the Amiga device, including TCP SYN/data and UDP payloads.
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <assert.h>
#include <stdio.h>
#include "../../machine/arm/cm5_guest.c"
int mac_start(int);
void mac_poll(void);
void mac_stop(void);
static byte frame[1520] = {2, 0x54, 0x41, 0x12, 0, 2, 2, 0x54, 0x41, 0x12, 0, 1, 8, 0};
static byte *ip = frame + 14;
static void send_data(int proto, int port, unsigned seq, unsigned ack, int flags, int data) {
    unsigned n = (proto == 6 ? 40 : 28) + (data ? 5 : 0);
    memcpy(frame, router, 6);
    memcpy(frame + 6, guest, 6);
    memset(ip, 0, 1500);
    ip[0] = 0x45;
    put16(ip + 2, n);
    ip[8] = 64;
    ip[9] = proto;
    put32(ip + 12, CLIENT);
    put32(ip + 16, 0x0a000202);
    put16(ip + 20, 31001);
    put16(ip + 22, port);
    if (proto == 6) {
        put32(ip + 24, seq);
        put32(ip + 28, ack);
        ip[32] = 0x50;
        ip[33] = flags;
        put16(ip + 34, 8192);
    } else
        put16(ip + 24, n - 20);
    if (data)
        memcpy(ip + n - 5, "Amiga", 5);
    finish(ip, n);
    for (unsigned i = 0; i < n + 14; i += 4)
        guest_write(i, get32(frame + i));
    guest_write(SEND, n + 14);
    mac_poll();
}
static void await_frame(int data) {
    for (int i = 0; i < 3000; i++) {
        mac_poll();
        unsigned n = guest_read(RECV);
        if (n) {
            for (unsigned j = 0; j < n; j += 4)
                put32(frame + j, guest_read(RX + j));
            guest_write(RECV, 0);
            assert(valid(ip, n - 14) && get32(ip + 16) == CLIENT && get16(ip + 22) == 31001);
            if (!data || (n > 42 && !memcmp(frame + n - 5, "reply", 5)))
                return;
        }
        usleep(1000);
    }
    assert(!"missing translated reply");
}
static void run(int tcp) {
    int s = socket(AF_INET, tcp ? SOCK_STREAM : SOCK_DGRAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t len = sizeof a;
    assert(!bind(s, (void *)&a, len) && !getsockname(s, (void *)&a, &len));
    int port = ntohs(a.sin_port), peer = s;
    if (tcp) {
        assert(!listen(s, 1));
        send_data(6, port, 10, 0, 2, 0);
        await_frame(0);
        assert((ip[33] & 18) == 18 && get32(ip + 28) == 11);
        unsigned ack = get32(ip + 24) + 1;
        send_data(6, port, 11, ack, 16, 0);
        peer = accept(s, NULL, NULL);
        assert(peer >= 0);
        send_data(6, port, 11, ack, 24, 1);
    } else
        send_data(17, port, 0, 0, 0, 1);
    char b[10];
    int n = -1;
    for (int i = 0; i < 2000 && n < 0; i++) {
        mac_poll();
        n = recvfrom(peer, b, sizeof b, MSG_DONTWAIT, (void *)&a, &len);
        usleep(500);
    }
    assert(n == 5 && !memcmp(b, "Amiga", 5));
    assert((tcp ? write(peer, "reply", 5) : sendto(s, "reply", 5, 0, (void *)&a, len)) == 5);
    await_frame(1);
    if (tcp)
        close(peer);
    close(s);
}
int main(void) {
    alarm(12);
    assert(mac_start(1));
    run(0);
    run(1);
    mac_stop();
    puts("Pi4000 NAT through libslirp: UDP and TCP loopback passed");
}
