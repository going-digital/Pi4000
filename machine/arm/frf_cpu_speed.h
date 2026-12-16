/* Pi4000 v1.37: the CPU speed brake's arithmetic, apart from the JIT so it can
 * be tested on a PC (tests/test_v137_cpu_speed.c). ExecutionLoop.c calls it
 * between translated units with the 68k instructions run so far and the time.
 * SPDX-License-Identifier: MIT
 */
#ifndef FRF_CPU_SPEED_H
#define FRF_CPU_SPEED_H
#include <stdint.h>

typedef struct {
    uint32_t ips;          /* the speed it was started with, 0 = off      */
    uint64_t t, ins;       /* time and instruction count at the last call */
    int64_t  credit;       /* instructions x timer ticks still allowed    */
} frf_thr_t;

/* Returns the timer ticks to wait before the 68k may go on (0 = go now).
   f: timer ticks a second. At most 1 ms is saved up (a 68k asleep on STOP
   does not get to run fast afterwards), at most 20 ms owed. */
static inline uint64_t frf_thr_step(frf_thr_t *s, uint64_t now, uint64_t ins, uint32_t ips, uint64_t f)
{
    if (!ips) { s->ips = 0; return 0; }
    if (ips != s->ips) { s->ips = ips; s->t = now; s->ins = ins; s->credit = 0; return 0; }
    uint64_t dt = now - s->t;
    if (dt > f) dt = f;
    s->t = now;
    int64_t cap = (int64_t)ips * (int64_t)(f / 1000u);
    s->credit += (int64_t)(dt * ips);
    if (s->credit > cap) s->credit = cap;
    s->credit -= (int64_t)(ins - s->ins) * (int64_t)f;
    s->ins = ins;
    if (s->credit < -20 * cap) s->credit = -20 * cap;
    if (s->credit >= 0) return 0;
    return (uint64_t)((-s->credit + (int64_t)ips - 1) / (int64_t)ips);
}
#endif
