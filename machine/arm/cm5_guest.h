// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
// Aligned big-endian longwords, offsets in bytes.
#define NIC_BASE 0xde6000u
#define NIC_MAGIC 0x544e4554u
#define NIC_LIMIT 0x1f00
enum {
    TX = 0,
    RX = 0x800,
    ID = 0x1000,
    SEND = 0x1004,
    RECV = 0x1008,
    COMMAND = 0x100c,
    STATE = 0x1010,
    AP_COUNT = 0x1014,
    RESULT = 0x1018,
    GENERATION = 0x101c,
    SSID = 0x1020,
    SECRET = 0x1040,
    FIXTURE = 0x10c0,
    NOTICE = 0x10a0,
    CURRENT = 0x1080,
    NETWORKS = 0x1100,
    STRIDE = 48
};
enum { RADIO_ON = 1, RADIO_OFF, SCAN, USE, SAVE, FORGET };
#define FRAME_MAX 1514
#define NIC_MAC {2, 0x54, 0x41, 0x12, 0, 1}
#ifndef __m68k__
uint32_t guest_read(unsigned offset);
void guest_write(unsigned offset, uint32_t value);
typedef void (*guest_output)(const uint8_t *, unsigned);
typedef int (*guest_control)(unsigned, const char *, const char *);
void guest_poll(uint32_t ms, uint32_t address, uint32_t dns, guest_output output,
                guest_control control);
int guest_input(const uint8_t *, unsigned);
void guest_notice(const char *);
void guest_status(unsigned state, const char *ssid, unsigned count);
void guest_network(unsigned i, const char *ssid, int rssi, int channel, const uint8_t *bssid,
                   int known);
#endif
