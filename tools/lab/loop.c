// SPDX-License-Identifier: MIT
#include <arpa/inet.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <time.h>
#include "../../machine/arm/lab.h"
static int sock = -1;
int loop_start(const char *path) {
    uint8_t key[32];
    FILE *f = fopen(path, "rb");
    if (!f || fread(key, 1, 32, f) != 32 || fgetc(f) != EOF || fclose(f))
        return 0;
    unsigned any = 0;
    for (int i = 0; i < 32; i++)
        any |= key[i];
    if (!any)
        return 0;
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int port = getenv("P4LAB_PORT") ? atoi(getenv("P4LAB_PORT")) : 40768;
    if (port < 0 || port > 65535)
        return 0;
    addr.sin_port = htons(port);
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    socklen_t len = sizeof addr;
    if (sock < 0 || bind(sock, (void *)&addr, len) || getsockname(sock, (void *)&addr, &len))
        return 0;
    uint64_t session;
    arc4random_buf(&session, 8);
    lab_init(key, session, "Mac/Emu68/" LAB_BUILD);
    fprintf(stderr, "P4LAB 127.0.0.1:%u\n", ntohs(addr.sin_port));
    fflush(stderr);
    return 1;
}
void loop_poll(void) {
    for (int i = 0; i < 4; i++) {
        struct sockaddr_in peer;
        socklen_t len = sizeof peer;
        uint8_t req[59], reply[LAB_MAX];
        ssize_t n = recvfrom(sock, req, sizeof req, MSG_DONTWAIT, (void *)&peer, &len);
        if (n < 0)
            return;
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        unsigned r = lab_packet(req, n, reply, ts.tv_sec * 1000ull + ts.tv_nsec / 1000000);
        if (r)
            sendto(sock, reply, r, 0, (void *)&peer, len);
    }
}
