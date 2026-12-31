/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdio.h>
#include "frf_native_keyboard.h"
#include "frf_r19_hid_descriptor.h"
#include "bm_mouse.h"

volatile int bm_kbjoy_layout;
volatile uint32_t bm_kbd_hold_max_us;
void bm_log_ev(int a, int b, int c, uint32_t d) { (void)a; (void)b; (void)c; (void)d; }
void aga_virtual_kbjoy_set(unsigned d, unsigned f) { (void)d; (void)f; }
void bm_power_key_request(void) {}
void bm_shot_request(void) {}
void frf_vcia_guest_soft_reset_request(void) {}
void frf_vcia_osd_hotkey(void) {}
static unsigned count;
static uint8_t keys[8];
static void emit(void *ctx, uint8_t raw)
{
    (void)ctx;
    assert(count < sizeof keys);
    keys[count++] = raw;
}

static void keyboard(void)
{
    struct frf_native_keyboard k = {0};
    const uint8_t a[8] = {0,0,4}, idle[8] = {0};
    frf_native_keyboard_report(&k, a, emit, NULL);
    frf_native_keyboard_report(&k, a, emit, NULL);
    frf_native_keyboard_report(&k, idle, emit, NULL);
    assert(count == 2 && keys[0] == 0x20 && keys[1] == 0xa0);
    const uint8_t home[8] = {0,0,0x4a};
    frf_native_keyboard_report(&k, home, emit, NULL);
    frf_native_keyboard_report(&k, home, emit, NULL);
    frf_native_keyboard_report(&k, idle, emit, NULL);
    assert(count == 4 && keys[2] == 0x7f && keys[3] == 0xff);
}

static const uint8_t mouse_desc[] = {
    5,1, 9,2, 0xa1,1, 9,1, 0xa1,0, 0x85,2,
    5,9, 0x19,1, 0x29,3, 0x15,0, 0x25,1, 0x75,1, 0x95,3, 0x81,2,
    0x75,5, 0x95,1, 0x81,3, 5,1, 9,0x30, 9,0x31, 9,0x38,
    0x15,0x81, 0x25,127, 0x75,8, 0x95,3, 0x81,6, 0xc0,0xc0
};
static void mouse(void)
{
    struct bm_mouse m;
    assert(bm_mouse_parse(&m, mouse_desc, sizeof mouse_desc));
    uint8_t data[] = {2,5,0xf9,10,0xff};
    int v[4];
    assert(!bm_mouse_read(&m, data, 4, v));
    assert(bm_mouse_read(&m, data, 5, v));
    assert(v[0] == 5 && v[1] == -7 && v[2] == 10 && v[3] == -1);
    assert(bm_wheel_key(v[3]) == 0x7b);
    data[0] = 3;
    assert(!bm_mouse_read(&m, data, 5, v));
}

/* The 0000:3825 receiver uses a report ID and two packed signed
   12-bit fields. The ID must never be mistaken for button 1. */
static void packed_mouse(void)
{
    const uint8_t desc[] = {
        5,1, 9,2, 0xa1,1, 0x85,1, 9,1, 0xa1,0,
        5,9, 0x19,1, 0x29,3, 0x15,0, 0x25,1, 0x95,3, 0x75,1, 0x81,2,
        0x95,1, 0x75,5, 0x81,1, 5,1, 9,0x30, 9,0x31, 0x16,0,0xf8,
        0x26,255,7, 0x75,12, 0x95,2, 0x81,6, 9,0x38, 0x15,0x81,
        0x25,127, 0x75,8, 0x95,1, 0x81,6, 0xc0,0xc0
    };
    struct bm_mouse m;
    int v[4];
    assert(bm_mouse_parse(&m, desc, sizeof desc));
    const uint8_t r[] = {1,2,0xf9,0xaf,0,1};
    assert(bm_mouse_read(&m, r, sizeof r, v));
    assert(v[0] == 2 && v[1] == -7 && v[2] == 10 && v[3] == 1);
    assert(bm_wheel_key(v[3]) == 0x7a);
}

static void gamepad(void)
{
    const uint8_t desc[] = {
        5,1, 9,5, 0xa1,1, 0x85,3, 9,0x30, 9,0x31,
        0x15,0, 0x26,255,0, 0x75,8, 0x95,2, 0x81,2,
        5,9, 0x19,1, 0x29,8, 0x15,0, 0x25,1, 0x75,1, 0x95,8, 0x81,2, 0xc0
    };
    struct frf_hid_map map;
    assert(!frf_hid_gamepad_parse(&map, mouse_desc, sizeof mouse_desc));
    assert(frf_hid_gamepad_parse(&map, desc, sizeof desc));
    uint8_t data[] = {3,0,128,1};
    uint16_t joy;
    int fire;
    assert(frf_hid_gamepad_decode(&map, data, sizeof data, &joy, &fire));
    assert(joy == 0x300 && fire);
    data[1] = 128; data[2] = 255; data[3] = 0;
    assert(frf_hid_gamepad_decode(&map, data, sizeof data, &joy, &fire));
    assert(joy == 1 && !fire);
    data[2] = 128;
    assert(frf_hid_gamepad_decode(&map, data, sizeof data, &joy, &fire));
    assert(joy == 0 && !fire);
    data[0] = 4;
    assert(!frf_hid_gamepad_decode(&map, data, sizeof data, &joy, &fire));
}
int main(void)
{
    keyboard();
    mouse();
    packed_mouse();
    gamepad();
    puts("Keyboard, mouse and HID gamepad report tests passed");
    return 0;
}
