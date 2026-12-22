// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "cpu00.h"
#include "internal.h"
#include "aga/regs.h"
#include <stdio.h>

enum { CHIP = 512*1024, ROM = 256*1024, DD = 901120 };
typedef struct {
    uint8_t r[16], mask, pending, stopped, latched, asserted;
    uint8_t shift, bits, cnt, sp, tx_pending, flag_low, alarm_pending;
    uint16_t timer[2], reload[2];
    uint32_t tod, alarm, snapshot;
} cia_t;

typedef struct {
    uint8_t chip[4*CHIP], rom[2*ROM];
    unsigned rom_size;
    int a600;
    uint8_t *slow;
    aga_t *aga;
    cpu00 *cpu;
    cia_t cia[2];
    int overlay;
    int pins;
    uint64_t ipl_due[8], mask_due, vertb_ack_due;
    uint64_t cck, slots[9], waits, interrupts[8], cia_waits;
    uint64_t blocked[9], long_lines;
    int slot_h, slot_v, trace_slot;
    FILE *trace;
    int trace_frame;
} a500;

void cia_cnt(a500 *m, int bank, int high, int sp);
void cia_flag(a500 *m, int bank, int low);
int cia_key(a500 *m, uint8_t raw);
void cia_tick(a500 *m);
void cia_pulse(a500 *m, int bank);
void cia_index(void *ctx, int drive);
uint8_t cia_access(a500 *m, unsigned bank, unsigned reg, int write, uint8_t data);
a500 *a500_create(void);
a500 *a500_model(int ntsc, int enhanced, int slow);
a500 *a500_board(int ntsc, unsigned chip_size, int denise, int slow, int a600);
int a500_access(void *ctx, cycle00 *e);
void a500_destroy(a500 *m);
int a500_tests(void);
