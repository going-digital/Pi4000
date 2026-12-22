// SPDX-License-Identifier: GPL-2.0-only
#include "a500.h"
#include <stdlib.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%d: %s\n", __LINE__, #x); exit(1); } } while (0)
#define W(r,v) aga_custom_wput(a,r,v)
#define R(r) aga_custom_rget(a,r)

static void timers(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    // Assert the real overlay pin only when configured as an output.
    cia_access(m, 0, 0, 1, 0);
    CHECK(m->overlay);
    cia_access(m, 0, 2, 1, 3);
    CHECK(!m->overlay);
    cia_access(m, 1, 13, 1, 0x81);
    cia_access(m, 1, 4, 1, 1);
    cia_access(m, 1, 5, 1, 0);
    cia_access(m, 1, 14, 1, 0x19);
    W(INTENA, 0xe000);
    cia_tick(m);
    CHECK(!aga_get_ipl(a));
    cia_tick(m);
    CHECK(aga_get_ipl(a) == 6 && !(m->cia[1].r[14] & 1));
    W(INTREQ, INTF_EXTER);
    CHECK(!aga_get_ipl(a));
    cia_tick(m);
    CHECK(aga_get_ipl(a) == 6);
    CHECK(cia_access(m, 1, 13, 0, 0) == 0x81);
    W(INTREQ, INTF_EXTER);
    cia_tick(m);
    CHECK(!aga_get_ipl(a));
    m->cia[0].tod = 0xffff;
    CHECK(cia_access(m, 0, 10, 0, 0) == 0);
    cia_pulse(m, 0);
    CHECK(cia_access(m, 0, 8, 0, 0) == 255);
    CHECK(cia_access(m, 0, 10, 0, 0) == 1);
    a500_destroy(m);
}

static void blitter(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    CHECK(!(R(VPOSR) & 0x7f00) && R(DENISEID) == 0xffff);
    W(FMODE, 3);
    W(BEAMCON0, 0);
    W(BLTSIZH, 1);
    CHECK(!a->blt.busy && !a->regs[FMODE/2]);
    W(BLTCON0, 0x09f0); // D = A, two rows of two words
    W(BLTAFWM, 0xffff); W(BLTALWM, 0x0fff);
    W(BLTAPTL, 0x100); W(BLTDPTL, 0x200);
    W(BLTAMOD, 2); W(BLTDMOD, 2);
    chip_wr16(a, 0x100, 0x1234);
    chip_wr16(a, 0x102, 0xf678);
    chip_wr16(a, 0x106, 0x9abc);
    chip_wr16(a, 0x108, 0xdef0);
    W(BLTSIZE, 0x82);
    aga_run_cycles(a, 16);
    CHECK(a->blt.busy && !chip_rd16(a, 0x200) && a->blt.apt == 0x100);
    W(DMACON, 0x8240);
    aga_run_cycles(a, 1);
    CHECK(a->grant.type == AGA_DMA_BLITTER && a->grant.addr == 0x100);
    chip_wr16(a, 0x100, 0); // first source was already latched
    aga_run_cycles(a, 2);
    CHECK(!chip_rd16(a, 0x200));
    aga_run_cycles(a, 1);
    CHECK(chip_rd16(a, 0x200) == 0x1234 && !chip_rd16(a, 0x202));
    W(DMACON, DMAF_BLTEN);
    aga_run_cycles(a, 24);
    CHECK(!chip_rd16(a, 0x202) && !(R(INTREQR) & INTF_BLIT));
    W(DMACON, 0x8040);
    for (int i=0; i<32 && !chip_rd16(a, 0x208); ++i) aga_run_cycles(a,1);
    CHECK(chip_rd16(a, 0x202) == 0x678 && !chip_rd16(a, 0x204));
    CHECK(chip_rd16(a, 0x206) == 0x9abc && chip_rd16(a, 0x208) == 0xef0);
    CHECK((R(DMACONR) & DMAF_BBUSY) && !(R(INTREQR) & INTF_BLIT));
    aga_run_cycles(a, 2);
    CHECK(!(R(DMACONR) & DMAF_BBUSY) && (R(INTREQR) & INTF_BLIT));
    aga_run_frame(a);
    CHECK(aga_last_frame_cck(a) == 227*313 && (R(INTREQR) & INTF_VERTB));
    a500_destroy(m);
}

// A real MOVE.W competes with a four-channel blit. Keep the prefetch in ROM.
static void priority(int nasty)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    m->overlay = 0;
    W(DMACON, 0x8240 | (nasty ? DMAF_BLTPRI : 0));
    W(BLTCON0, 0x0fff);
    W(BLTDPTL, 0x100);
    W(BLTSIZE, 0x48);
    state00 s = {.pc=0xfc0000, .ir=0x3010, .next=0x4e71, .sr=0x2000, .a={0x100}};
    cpu00_seed(m->cpu, &s);
    int64_t clocks = cpu00_step(m->cpu);
    cpu00_get(m->cpu, &s);
    CHECK(clocks == 8+2*(int64_t)m->waits && m->slots[AGA_DMA_CPU] == 1);
    if (nasty) CHECK(m->waits > 30 && s.d[0] == 0xffff);
    else CHECK(m->waits == 4 && !s.d[0]); // three blitter grants plus refresh
    a500_destroy(m);
}

// First line pixel goes to scratch D, subsequent pixels follow C. Check that
// C is sampled before D, including when both addresses later coincide.
static void vectors(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    W(DMACON, 0x8240);
    W(BLTCON0, 0x0bfa); // A OR C
    W(BLTCON1, BLTCON1_LINE | BLTCON1_SIGN | BLTCON1_SUD);
    W(BLTADAT, 0x8000); W(BLTAFWM, 0xffff);
    W(BLTAPTL, 0x8000); W(BLTCPTL, 0x100); W(BLTDPTL, 0x200);
    W(BLTSIZE, 0x102);
    aga_run_cycles(a, 2);
    CHECK(a->grant.type == AGA_DMA_BLITTER && a->grant.reg == BLTCDAT);
    chip_wr16(a, 0x100, 1);
    aga_run_cycles(a, 2);
    CHECK(!chip_rd16(a, 0x200)); // refresh occupies h=3
    aga_run_cycles(a, 1);
    CHECK(chip_rd16(a, 0x200) == 0x8000);
    aga_run_cycles(a, 40);
    CHECK(!a->blt.busy && chip_rd16(a, 0x100) == 0x7001);
    a500_destroy(m);
}

static void clocks(void)
{
    a500 *m = a500_create();
    state00 s = {.pc=0xfc0000, .ir=0x60fe, .next=0x4e71, .sr=0x2700};
    m->rom[0] = 0x60;
    m->rom[1] = 0xfe; // BRA.S to self in ROM, ten clocks
    cpu00_seed(m->cpu, &s);
    cia_access(m, 0, 4, 1, 0xff);
    cia_access(m, 0, 5, 1, 0xff);
    cia_access(m, 0, 14, 1, 0x11);
    for (int i=0; i<15000; ++i) CHECK(cpu00_step(m->cpu) == 10);
    CHECK(m->cck == 75000 && m->cia[0].timer[0] == 65535-15000);
    CHECK(m->cia[0].tod == 1 && m->cia[1].tod == 75000/227);
    CHECK(m->slots[AGA_DMA_REFRESH] == 4*(75000/227+1));
    CHECK(!m->waits);
    a500_destroy(m);
}

static void audio(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    W(AUD0LCH+2, 0x100); W(AUD0LCH+4, 8); W(AUD0LCH+6, 160);
    W(DMACON, 0x8201);
    aga_run_cycles(a, 17);
    CHECK(!a->aud_words[0]);
    chip_wr16(a, 0x100, 0x1234);
    aga_run_cycles(a, 1);
    CHECK(a->grant.type == AGA_DMA_AUDIO && a->aud_words[0] == 1);
    CHECK(a->aud[0].playing == 0x1234);
    a500_destroy(m);
}

int a500_tests(void)
{
    timers();
    clocks();
    vectors();
    blitter();
    priority(0);
    priority(1);
    audio();
    puts("PAL A500 timers, overlay, DMA, blitter pipeline, CPU priority and audio passed");
    return 0;
}
