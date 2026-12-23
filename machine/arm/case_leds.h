/* TheA1200plus rev 0.6 J15. Both positions of JP3 use high = lit. */
#ifndef THEA1200PLUS_CASE_LEDS_H
#define THEA1200PLUS_CASE_LEDS_H
#include <stdint.h>

#define CASE_HD  (1u << 23)
#define CASE_FD  (1u << 24)
#define CASE_PWR (1u << 25)
#define CASE_ALL (CASE_HD | CASE_FD | CASE_PWR)

/* Core 0 publishes the effective /LED pin. Input mode releases the line.
 * Core 2 increments a sequence at both edges of each guest disk request.
 * Odd means busy. Even a complete transfer between two polls is visible. */
extern unsigned case_dim, case_hd_seq;
int case_led_init(void);
void case_led_tick(uint64_t now, uint64_t hz, int motor);
void case_led_park(void);
static inline void case_cia(uint8_t pra, uint8_t ddra)
{
    __atomic_store_n(&case_dim, ((pra | ~ddra) & 2) != 0, __ATOMIC_RELAXED);
}

struct case_state {
    uint64_t last_hd;
    unsigned seen, holding;
};

static inline unsigned case_levels(struct case_state *s, uint64_t now,
                                   uint64_t hz, unsigned seq, int motor, int dim)
{
    if (seq != s->seen) {
        s->seen = seq;
        s->last_hd = now;
        s->holding = 1;
    }
    if (now - s->last_hd >= hz / 10) s->holding = 0;
    unsigned mask = (seq & 1u) || s->holding ? CASE_HD : 0;
    if (motor) mask |= CASE_FD;
    /* A1200 /LED inactive is dim, never fully off. 250 Hz, 25% duty.
     * Use host time so turbo, PAL/NTSC and audio settings cannot change it. */
    if (!dim || now % (hz / 250) < hz / 1000) mask |= CASE_PWR;
    return mask;
}
#endif
