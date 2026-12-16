/* Pi4000 v1.37: the CPU speed brake (machine/arm/frf_cpu_speed.h).
 * A simulated JIT 68k running 500 million instructions a second, in units of
 * different sizes, against every speed of the menu: the average must match,
 * the 68k may never run more than ~1 ms ahead, and a STOP must not save up.
 * cc -std=c11 -Wall -Wextra -Werror tests/test_v137_cpu_speed.c -o /tmp/t && /tmp/t
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <stdlib.h>
#include "../machine/arm/frf_cpu_speed.h"

static const uint32_t speeds[] = { 55000000u, 37000000u, 20000000u, 12500000u, 10000000u,
                                   5000000u, 2800000u, 1400000u, 700000u };
#define F 54000000ull            /* Pi 4 timer */
#define JIT 500000000ull         /* the JIT's own speed, instructions a second */

int main(void)
{
    int fails = 0;
    for (unsigned k = 0; k < sizeof speeds / sizeof speeds[0]; k++) {
        uint32_t ips = speeds[k];
        frf_thr_t s = { 0 };
        uint64_t now = 1000, ins = 0, worst_ahead = 0, asleep = 0;
        srand(k + 1);
        frf_thr_step(&s, now, ins, ips, F);                  /* switched on */
        uint64_t t0 = now, i0 = ins, st = now, si = ins;   /* st/si: since the last wake-up */
        while (now - t0 < 2 * F) {                           /* two seconds */
            uint64_t n = 1 + (uint64_t)(rand() % 300);       /* one translated unit */
            ins += n;
            now += n * F / JIT + 1;
            int woke = 0;
            if (rand() % 20000 == 0) { now += F / 50; asleep += F / 50; woke = 1; }   /* a STOP: 20 ms asleep */
            now += frf_thr_step(&s, now, ins, ips, F);
            /* how far ahead of the speed is it? */
            if (woke) { st = now; si = ins - n; }
            double should = (double)(now - st) * ips / F + ips / 1000.0;   /* 1 ms may be saved up */
            double ahead = (double)(ins - si) - should;
            if (ahead > 0 && (uint64_t)ahead > worst_ahead) worst_ahead = (uint64_t)ahead;
        }
        double rate = (double)(ins - i0) * F / (double)(now - t0 - asleep);   /* awake time */
        double err = rate / ips - 1.0;
        /* after each STOP up to 1 ms is run at once: a little over the speed */
        int bad = err > 0.03 || err < -0.02 || worst_ahead > 400;
        printf("%-9u: %.0f a second (%+.2f %%), at most %llu instructions ahead of it (beyond 1 ms)%s\n", ips, rate, err * 100,
               (unsigned long long)worst_ahead, bad ? "  FAIL" : "");
        fails += bad;
    }
    /* off and on again */
    frf_thr_t s = { 0 };
    if (frf_thr_step(&s, 10, 0, 0, F) != 0 || s.ips) { puts("FAIL off"); fails++; }
    if (frf_thr_step(&s, 10, 0, 700000u, F) != 0) { puts("FAIL first call"); fails++; }
    if (frf_thr_step(&s, 11, 1000000u, 700000u, F) == 0) { puts("FAIL no wait after a burst"); fails++; }
    uint64_t w = frf_thr_step(&s, 12, 2000000000u, 700000u, F);
    if (w > F / 50 + 1) { printf("FAIL owed more than 20 ms (%llu ticks)\n", (unsigned long long)w); fails++; }
    puts(fails ? "FAIL" : "PASS: CPU speed brake");
    return fails != 0;
}
