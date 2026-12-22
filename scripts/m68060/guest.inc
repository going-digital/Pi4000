// SPDX-License-Identifier: MIT
// Opt-in deterministic fixture. No host sockets, passwords or disk writes.
#include "../../machine/arm/cm5_guest.h"
static unsigned radio = 2, known;
static void discard_ip(const uint8_t *p, unsigned n) {
    (void)p;
    (void)n;
}
static int simulate(unsigned c, const char *s, const char *k) {
    switch (c) {
    case RADIO_ON:
        radio = 2;
        return 1;
    case RADIO_OFF:
        radio = 0;
        return 1;
    case SCAN:
        return !!radio;
    case FORGET:
        known = 0;
        radio = 2;
        return 1;
    case SAVE:
    case USE:
        if (!radio || strcmp(s, "Test AP") || (strlen(k) < 8 && !known))
            return 0;
        if (c == SAVE)
            known = 1;
        radio = 4;
        return 1;
    }
    return 0;
}
static void simulated_service(void) {
    static const uint8_t ap[] = {2, 1, 2, 3, 4, 5};
    guest_poll(0, 0, 0, discard_ip, simulate);
    guest_network(0, "Test AP", -45, 6, ap, known);
    guest_status(radio, radio == 4 ? "Test AP" : "", !!radio);
}
