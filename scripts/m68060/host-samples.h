/* SPDX-License-Identifier: MPL-2.0 */
#pragma once
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
enum sample_area { CPU_LOOP, CHIPSET, RENDER, DISPLAY, FRONTEND, SAMPLE_COUNT };
extern volatile sig_atomic_t sample_area, no_thread_samples;
extern uint64_t display_ns, pacing_ns;
void sample_start(void);
void sample_end(FILE *out);
