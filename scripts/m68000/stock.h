// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "a500.h"
enum { STOCK_LIMIT = 24 + 2*ROM + DD };
struct stock_stats { uint64_t total, worst; unsigned late; };
a500 *stock_open(const uint8_t *data, size_t size);
int stock_field(a500 *m, int16_t pcm[2048]);
void stock_measure(struct stock_stats *stats, uint64_t ticks, uint64_t hz, aga_t *a);
