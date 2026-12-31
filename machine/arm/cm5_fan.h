// SPDX-License-Identifier: MIT
#pragma once

/* Official CM5 IO Board. Leave a 5 C margin to the lab abort limit.
 * Use the slowest step that holds the temperature, then try reducing it.
 * A stopped fan is intentional only when the measured window was off. */
static inline int cm5_fan_stalled(unsigned drive, unsigned edges, unsigned ms)
{
    return drive && edges < (ms + 499) / 500;
}

static inline unsigned cm5_fan_duty(unsigned mc, unsigned old, int fault)
{
    if (fault || !mc || mc >= 75000) return 100;
    if (mc < 55000 || (!old && mc < 60000)) return 0;
    if (mc >= 72000) return 80;
    if (mc >= 69000) return 60;
    if (mc >= 66000) return 40;
    if (mc >= 64000 || (old >= 30 && mc >= 62000)) return 30;
    return 20;
}
