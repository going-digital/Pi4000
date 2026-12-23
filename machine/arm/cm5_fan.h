// SPDX-License-Identifier: MIT
#pragma once
/* Fail high. Reduce speed gradually, with 3 C hysteresis on cooling. */
static inline unsigned cm5_fan_duty(unsigned mc, unsigned old, int fault)
{
    if (fault || !mc || mc >= 65000 || (old == 100 && mc >= 62000)) return 100;
    if (mc >= 55000 || (old >= 80 && mc >= 52000)) return 80;
    if (mc >= 45000 || (old >= 60 && mc >= 42000)) return 60;
    return 45;
}
