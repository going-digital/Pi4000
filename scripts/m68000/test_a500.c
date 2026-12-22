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
static void priority(int nasty, int slow)
{
    a500 *m = a500_model(0, 0, slow);
    aga_t *a = m->aga;
    m->overlay = 0;
    W(DMACON, 0x8240 | (nasty ? DMAF_BLTPRI : 0));
    W(BLTCON0, 0x0fff);
    W(BLTDPTL, 0x100);
    W(BLTSIZE, 0x48);
    state00 s = {.pc=0xfc0000, .ir=0x3010, .next=0x4e71, .sr=0x2000, .a={slow ? 0xc00100 : 0x100}};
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

static uint16_t transfer(a500 *m, int op, unsigned addr, unsigned data, unsigned lanes)
{
    cycle00 e = {.kind=op, .address=addr, .data=data, .lanes=lanes};
    CHECK(!a500_access(m, &e));
    return e.data;
}

static void memory(int enhanced)
{
    a500 *m = a500_model(0, enhanced, 1);
    aga_t *a = m->aga;
    m->rom[0] = 0x12;
    m->rom[1] = 0x34;
    CHECK(transfer(m, CPU00_READ, 0, 0, 3) == 0x1234);
    CHECK(transfer(m, CPU00_READ, 0xf80000, 0, 3) == 0x1234);
    transfer(m, CPU00_WRITE, 0, 0xdead, 3);
    transfer(m, CPU00_WRITE, 0xbfe201, 1, 1);
    transfer(m, CPU00_WRITE, 0xbfe001, 0, 1);
    CHECK(!m->overlay && !chip_rd16(a, 0));
    transfer(m, CPU00_WRITE, 0, 0x5678, 3);
    transfer(m, CPU00_WRITE, CHIP, 0x89ab, 3);
    transfer(m, CPU00_WRITE, 0xc00000, 0xcafe, 3);
    CHECK(transfer(m, CPU00_READ, 0x100000, 0, 3) == (enhanced ? 0x5678 : 0x89ab));
    CHECK(chip_rd16(a, 0xc00000) == (enhanced ? 0x5678 : 0x89ab));
    CHECK(transfer(m, CPU00_READ, 0xc00000, 0, 3) == 0xcafe);
    CHECK(transfer(m, CPU00_READ, 0xdff07c, 0, 3) == 0xcafe);
    transfer(m, CPU00_WRITE, 0xdff380, 0x12, 2);
    CHECK(a->regs[COLOR00/2] == 0x1212);
    transfer(m, CPU00_WRITE, 0xdff181, 0x34, 1);
    CHECK(a->regs[COLOR00/2] == 0x3434 && R(FMODE) == 0x3434);
    W(DDFSTRT, 0x3f); W(DDFSTOP, 0xd3);
    CHECK(a->pf.ddfstrt == (enhanced ? 0x3e : 0x3c));
    CHECK(a->pf.ddfstop == (enhanced ? 0xd2 : 0xd0));
    W(BLTCON0L, 0xf0);
    CHECK(a->blt.con0 == (enhanced ? 0xf0 : 0));
    W(AUD0LCH, 0x18); W(AUD0LCH+2, 1); W(AUD0LCH+4, 4);
    W(DMACON, 0x8201);
    aga_run_cycles(a, 18);
    CHECK(a->grant.type == AGA_DMA_AUDIO && a->grant.addr == (enhanced ? CHIP : 0));
    CHECK(a->aud[0].playing == 0x89ab && R(DENISEID) == 0x89ab);
    a500_destroy(m);
}

static void fields(int ntsc, int enhanced)
{
    a500 *m = a500_model(ntsc, enhanced, 0);
    aga_t *a = m->aga;
    int id = (ntsc << 12) | (enhanced << 13);
    CHECK((R(VPOSR) & 0x7f00) == id);
    W(BPLCON0, BPLCON0_LACE);
    for (int field=0; field<4; ++field) {
        W(COLOR00, (field+1)*0x111);
        int lines = (ntsc ? 263 : 313) - (field & 1);
        CHECK(aga_lines_per_frame(a) == lines);
        CHECK(!!(R(VPOSR) & 0x8000) == !(field & 1));
        int clocks = 0;
        for (int v=0; v<lines; ++v) {
            int extra = ntsc && ((field/2 + (field&1) + v) & 1);
            CHECK(a->vpos == v && a->maxhpos == 227+extra);
            CHECK(!!(R(VPOSR) & VPOSR_LOL) == extra);
            clocks += 227+extra;
            aga_run_line(a);
        }
        CHECK(aga_last_frame_cck(a) == clocks && a->weave_now);
    }
    const uint32_t *fb = aga_framebuffer(a);
    CHECK(a->weave_done && fb[10*AGA_OUT_W+40] == 0x333333);
    CHECK(fb[11*AGA_OUT_W+40] == 0x444444);
    W(BEAMCON0, ntsc ? BEAMCON0_DISPLAYPAL : 0);
    CHECK(a->ntsc == ntsc);
    aga_run_frame(a);
    CHECK(a->ntsc == (ntsc ^ enhanced) && (R(VPOSR) & 0x7f00) == id);
    a500_destroy(m);
}

static void copper(int enhanced)
{
    a500 *m = a500_model(0, enhanced, 0);
    aga_t *a = m->aga;
    const uint16_t list[] = {
        0x0141,0xfffe, // WAIT at line 1, h=$40
        0x0101,0xffff, // true SKIP
        COLOR00,0xfff, COLOR00+2,0x123,
        0x0201,0xffff, // false SKIP
        COLOR00+4,0x456, 0xffff,0xfffe
    };
    for (unsigned i=0; i<sizeof list/2; ++i) chip_wr16(a, 0x100+2*i, list[i]);
    W(COP1LCL, 0x100); W(DMACON, 0x8280); W(COPJMP1, 0);
    aga_run_cycles(a, 227+64);
    CHECK(!a->regs[COLOR00/2+1]);
    aga_run_line(a);
    CHECK(!a->regs[COLOR00/2] && a->regs[COLOR00/2+1] == 0x123);
    CHECK(a->regs[COLOR00/2+2] == 0x456);
    W(COP2LCL, 0x108);
    (void)R(COPJMP2);
    aga_run_line(a);
    CHECK(a->regs[COLOR00/2] == 0xfff);
    // CDANG opens the blitter on both models, but only ECS can reach $02e.
    chip_wr16(a, 0x200, BLTAFWM); chip_wr16(a, 0x202, 0xabcd);
    chip_wr16(a, 0x204, COPCON); chip_wr16(a, 0x206, 0);
    chip_wr16(a, 0x208, 0xffff); chip_wr16(a, 0x20a, 0xfffe);
    W(COPCON, 2); W(COP1LCL, 0x200); W(COPJMP1, 0);
    aga_run_line(a);
    CHECK(a->blt.afwm == 0xabcd && a->cop.danger == !enhanced);
    a500_destroy(m);
}

// Standard 320-pixel window. Six interleaved DMA channels read 20 words each.
static void video(int ham)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    W(DIWSTRT, 0x2c81); W(DIWSTOP, 0x2cc1);
    W(DDFSTRT, 0x38); W(DDFSTOP, 0xd0);
    W(BPLCON0, ham ? 0x6a00 : 0x6200);
    W(BPLCON2, 0x24);
    W(COLOR00, 0x123); W(COLOR00+2, 0xf95); W(COLOR00+34, 0x0f0);
    for (int i=0; i<6; ++i) {
        W(BPL1PTL+4*i, (i+1)*256);
        for (int j=0; j<20; ++j) {
            int pixel = ham ? (j ? 0x1a : 1) : 33;
            chip_wr16(a, (i+1)*256+2*j, (pixel>>i)&1 ? 0xffff : 0);
        }
    }
    W(DMACON, 0x8300);
    aga_run_cycles(a, 44*227);
    for (int i=0; i<=2; i+=2) {
        W(SPR0POS+8*i, 0x2c70); W(SPR0CTL+8*i, 0x2d00);
        W(SPR0DATB+8*i, 0); W(SPR0DATA+8*i, 0xffff);
    }
    aga_run_line(a);
    const uint32_t *line = aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
    int sprite_pixels = 0;
    for (int x=0; x<AGA_OUT_W; ++x) sprite_pixels += line[x] == 0x00ff00;
    CHECK(sprite_pixels == 32);
    CHECK(line[120] == (ham ? 0xff9955 : 0x774422));
    CHECK(line[0] == 0x112233 && line[790] == 0x112233);
    CHECK(line[400] == (ham ? 0xff99aa : 0x774422));
    for (int i=0; i<6; ++i) CHECK(a->pf.bplpt[i] == (i+1)*256+40);
    CHECK(R(CLXDAT) & 0x200);
    CHECK(R(CLXDAT) == 0x8000);
    a500_destroy(m);
}

int a500_tests(void)
{
    for (int enhanced=0; enhanced<2; ++enhanced) {
        memory(enhanced);
        fields(0, enhanced);
        fields(1, enhanced);
        copper(enhanced);
    }
    video(0);
    video(1);
    timers();
    clocks();
    vectors();
    blitter();
    priority(0, 0);
    priority(0, 1);
    priority(1, 0);
    audio();
    puts("A500 PAL/NTSC fields, memory, CIA, DMA, Copper, display, sprites, blitter and audio passed");
    return 0;
}
