// SPDX-License-Identifier: MIT
#include "../../machine/arm/lab.h"
extern int mac_start(int), loop_start(const char *);
extern void mac_poll(void), mac_stop(void), loop_poll(void);
static int uplink, lab_active;
static uint8_t mx, my, mouse_buttons, joy_fire;
static uint16_t joystick;
static void host_input(unsigned kind, int x, int y, unsigned buttons) {
    if (kind == LAB_MOUSE) {
        mx += x;
        my += y;
        mouse_buttons = buttons;
    }
    if (kind == LAB_JOY) {
        joystick = (uint8_t)x * 256u + (uint8_t)y;
        joy_fire = buttons;
    }
    if (kind == LAB_KEY) {
        cia[0][12] = ~((buttons << 1) | (buttons >> 7));
        icr[0] |= 8;
        if (imask[0] & 8)
            aga_custom_wput(aga, 0x9c, 0x8008);
    }
}
static void service_host(void) {
    if (uplink)
        mac_poll();
    if (!lab_active)
        return;
    static unsigned previous;
    unsigned f = aga_frame_count(aga);
    if (f != previous) {
        previous = f;
        int16_t audio[4096];
        int n = aga_audio_pull(aga, audio, 2048, 48000);
        lab_audio(audio, n, 48000);
        lab_frame(aga_framebuffer(aga), AGA_OUT_W, AGA_OUT_H, f, host_input);
        lab_stats(published, 0xffffffffu, 0);
    }
    loop_poll();
}
