// SPDX-License-Identifier: MIT
// Single-threaded user-mode uplink for the existing Pi4000 NAT. No TAP,
// forwarding rules or privileges. Only the emulator event loop calls this.
#include <arpa/inet.h>
#include <poll.h>
#include <libslirp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../../machine/arm/cm5_guest.h"

static Slirp *net;
static int64_t clock_ns(void *opaque) {
    (void)opaque;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}
static void noop(void *p) { (void)p; }
static void watch(slirp_os_socket fd, void *p) {
    (void)fd;
    (void)p;
}
static void error_msg(const char *s, void *p) {
    (void)p;
    fprintf(stderr, "slirp: %s\n", s);
}
struct deadline {
    SlirpTimerCb cb;
    void *arg;
    int64_t ms;
    struct deadline *next;
};
static struct deadline *timers;
static void *create_timer(SlirpTimerCb cb, void *arg, void *p) {
    (void)p;
    struct deadline *d = malloc(sizeof *d);
    if (!d)
        abort();
    *d = (struct deadline){cb, arg, -1, timers};
    return timers = d;
}
static void modify_timer(void *t, int64_t ms, void *p) {
    (void)p;
    ((struct deadline *)t)->ms = ms;
}
static void release_timer(void *t, void *p) {
    (void)p;
    struct deadline **link = &timers;
    while (*link && *link != t)
        link = &(*link)->next;
    if (*link) {
        *link = (*link)->next;
        free(t);
    }
}
static struct pollfd fds[512];
static unsigned count;
static int add_fd(slirp_os_socket fd, int events, void *p) {
    (void)p;
    if (count >= 512)
        return -1;
    fds[count] = (struct pollfd){fd,
                                 ((events & SLIRP_POLL_IN) ? POLLIN : 0) |
                                     ((events & SLIRP_POLL_OUT) ? POLLOUT : 0) |
                                     ((events & SLIRP_POLL_PRI) ? POLLPRI : 0),
                                 0};
    return count++;
}
static int ready(int i, void *p) {
    (void)p;
    if (i < 0 || (unsigned)i >= count)
        return SLIRP_POLL_ERR;
    int e = fds[i].revents;
    return (e & POLLIN ? SLIRP_POLL_IN : 0) | (e & POLLOUT ? SLIRP_POLL_OUT : 0) |
           (e & POLLPRI ? SLIRP_POLL_PRI : 0) | (e & POLLERR ? SLIRP_POLL_ERR : 0) |
           (e & POLLHUP ? SLIRP_POLL_HUP : 0);
}
static slirp_ssize_t receive_packet(const void *d, size_t n, void *p) {
    (void)p;
    guest_input(d, n);
    return n;
}
static void send_ip(const uint8_t *ip, unsigned len) {
    uint8_t frame[1514] = {0x52, 0x55, 10, 0, 2, 2, 2, 0x54, 0x41, 0x12, 0, 3, 8, 0};
    memcpy(frame + 14, ip, len);
    slirp_input(net, frame, len + 14);
}
int mac_start(int allow_loopback) {
    static const SlirpCb cb = {.send_packet = receive_packet,
                               .guest_error = error_msg,
                               .clock_get_ns = clock_ns,
                               .timer_new = create_timer,
                               .timer_mod = modify_timer,
                               .timer_free = release_timer,
                               .register_poll_socket = watch,
                               .unregister_poll_socket = watch,
                               .notify = noop};
    SlirpConfig cfg = {.version = 6,
                       .in_enabled = true,
                       .disable_dhcp = true,
                       .disable_host_loopback = !allow_loopback};
    cfg.vnetwork.s_addr = inet_addr("10.0.2.0");
    cfg.vnetmask.s_addr = inet_addr("255.255.255.0");
    cfg.vhost.s_addr = inet_addr("10.0.2.2");
    cfg.vnameserver.s_addr = inet_addr("10.0.2.3");
    cfg.vdhcp_start.s_addr = inet_addr("10.0.2.15");
    net = slirp_new(&cfg, &cb, NULL);
    if (!net)
        return 0;
    // Advertise the static upstream NIC to slirp before receiving replies.
    uint8_t arp[60] = {255, 255, 255, 255, 255, 255, 2, 0x54, 0x41, 0x12, 0,    3,    8, 6,
                       0,   1,   8,   0,   6,   4,   0, 1,    2,    0x54, 0x41, 0x12, 0, 3,
                       10,  0,   2,   15,  0,   0,   0, 0,    0,    0,    10,   0,    2, 2};
    slirp_input(net, arp, sizeof arp);
    slirp_pollfds_poll(net, 0, ready, NULL);
    return 1;
}
static int reject(unsigned c, const char *s, const char *k) {
    (void)c;
    (void)s;
    (void)k;
    return 0;
}
void mac_poll(void) {
    int64_t ms = clock_ns(NULL) / 1000000;
    guest_poll(ms, 0x0a00020f, 0x0a000203, send_ip, reject);
    for (struct deadline *d = timers; d; d = d->next)
        if (d->ms >= 0 && d->ms <= ms) {
            d->ms = -1;
            d->cb(d->arg);
            break;
        }
    count = 0;
    uint32_t timeout = 0;
    slirp_pollfds_fill_socket(net, &timeout, add_fd, NULL);
    int r = poll(fds, count, 0);
    slirp_pollfds_poll(net, r < 0, ready, NULL);
}
void mac_stop(void) {
    slirp_cleanup(net);
    net = NULL;
}
