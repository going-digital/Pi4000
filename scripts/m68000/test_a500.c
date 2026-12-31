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
    for (int bank=0;bank<2;++bank) {
        cia_access(m,bank,14,1,0xff);
        CHECK(cia_access(m,bank,14,0,0)==0x6f);
        cia_access(m,bank,14,1,0);
        cia_access(m,bank,15,1,0x80);
        CHECK(cia_access(m,bank,15,0,0)==0x80);
        cia_access(m,bank,15,1,0);
    }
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

static void tod_alarm(void)
{
    a500 *m = a500_create();
    for (int bank=0; bank<2; ++bank) {
        cia_t *c = &m->cia[bank];
        cia_access(m,bank,13,1,0x84);
        c->tod = 0x12fffe;
        c->alarm = 0x12f000;
        cia_pulse(m,bank);
        CHECK(!c->pending);
        cia_pulse(m,bank);
        CHECK(c->tod == 0x130000 && cia_access(m,bank,13,0,0) == 0x84);
        c->alarm = 0x130001;
        cia_pulse(m,bank);
        CHECK(cia_access(m,bank,13,0,0) == 0x84);
        c->tod = 0xffffff;
        c->alarm = 0;
        cia_pulse(m,bank);
        CHECK(!c->tod && cia_access(m,bank,13,0,0) == 0x84);

        // Rewriting an equal value is not a fresh match.
        cia_access(m,bank,8,1,0);
        cia_tick(m);
        CHECK(!c->pending);
        cia_access(m,bank,8,1,1);
        cia_access(m,bank,8,1,0);
        CHECK(!c->pending);
        cia_pulse(m,bank);
        cia_tick(m);
        CHECK(cia_access(m,bank,13,0,0) == 0x84);
        cia_access(m,bank,15,1,128);
        cia_access(m,bank,8,1,1);
        CHECK(!c->pending);
        cia_tick(m);
        CHECK(cia_access(m,bank,13,0,0) == 0x84);
        cia_tick(m);
        CHECK(!c->pending);
    }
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
    for (int i=0; i<32 && a->blt.busy; ++i) aga_run_cycles(a,1);
    CHECK(!(R(DMACONR) & DMAF_BBUSY) && !(R(INTREQR) & INTF_BLIT));
    CHECK(!chip_rd16(a, 0x208));
    aga_run_cycles(a,1);
    CHECK(!chip_rd16(a, 0x208));
    aga_run_cycles(a,1);
    CHECK(chip_rd16(a, 0x202) == 0x678 && !chip_rd16(a, 0x204));
    CHECK(chip_rd16(a, 0x206) == 0x9abc && chip_rd16(a, 0x208) == 0xef0);
    CHECK(!(R(INTREQR) & INTF_BLIT));
    aga_run_cycles(a,1);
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
    W(BLTSIZE, 0x50);
    // Start after the first empty D slot, with 15 source groups left.
    aga_run_cycles(a,10);
    CHECK(a->blt.pending && a->blt.phase==0);
    state00 s = {.pc=0xfc0000, .ir=0x3010, .next=0x4e71, .sr=0x2000, .a={slow ? 0xc0011e : 0x11e}};
    cpu00_seed(m->cpu, &s);
    int64_t clocks = cpu00_step(m->cpu);
    cpu00_get(m->cpu, &s);
    CHECK(clocks == 8+2*(int64_t)m->waits && m->slots[AGA_DMA_CPU] == 1);
    // The CPU gets the idle slot before the final D transfer.
    if (nasty) CHECK(m->waits > 30 && !s.d[0] && chip_rd16(a,0x11e)==0xffff);
    else CHECK(m->waits == 3 && m->blocked[AGA_DMA_BLITTER] == 3 && !s.d[0]);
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
    aga_run_cycles(a, 5); // startup, idle, refresh, C
    CHECK(a->grant.type == AGA_DMA_BLITTER && a->grant.reg == BLTCDAT);
    chip_wr16(a, 0x100, 1);
    aga_run_cycles(a, 3);
    CHECK(!chip_rd16(a, 0x200)); // refresh occupies h=5 and 7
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

static void serial(void)
{
    a500 *m=a500_create();
    cia_access(m,0,13,1,0x98);
    CHECK(cia_key(m,0x20) && !cia_key(m,0xa0));
    CHECK(cia_access(m,0,12,0,0)==0xbf && cia_access(m,0,13,0,0)==0x88);
    CHECK(cia_key(m,0xa0) && cia_access(m,0,12,0,0)==0xbe);
    CHECK(cia_access(m,0,13,0,0)==0x88);
    cia_flag(m,0,1);
    CHECK(cia_access(m,0,13,0,0)==0x90);
    cia_flag(m,0,1);
    CHECK(!cia_access(m,0,13,0,0));
    cia_access(m,1,4,1,1); cia_access(m,1,5,1,0);
    cia_access(m,1,14,1,0x51); cia_access(m,1,12,1,0xa5);
    unsigned byte=0;
    for (int i=0;i<32;++i) {
        cia_tick(m);
        if ((i&3)==3) byte=2*byte+m->cia[1].sp;
        CHECK(!!(m->cia[1].pending&8)==(i==31));
    }
    CHECK(byte==0xa5);
    a500_destroy(m);
}

static void constant_pcm(int ntsc)
{
    a500 *m=a500_model(ntsc,0,0);
    aga_t *a=m->aga;
    W(AUD0VOL,64); W(AUD0PER,60000); W(AUD0DAT,0x4040);
    aga_run_cycles(a,40000);
    int16_t pcm[2048];
    int count=aga_audio_pull(a,pcm,1024,48000);
    CHECK(count==40000LL*48000/(ntsc ? 3579545 : 3546895));
    for (int i=0;i<count;++i) CHECK(pcm[2*i]==8192 && !pcm[2*i+1]);
    a500_destroy(m);
}

static void modulation(void)
{
    a500 *m=a500_create();
    aga_t *a=m->aga;
    chip_wr16(a,0x100,33); chip_wr16(a,0x102,260);
    W(AUD0LCL,0x100); W(AUD0LEN,2); W(AUD0PER,160);
    W(ADKCON,0x8011); W(DMACON,0x8201);
    aga_run_cycles(a,18+227);
    CHECK(a->aud[1].vol==33 && a->aud[1].per!=260);
    aga_run_cycles(a,320);
    CHECK(a->aud[1].vol==33 && a->aud[1].per==260);
    W(AUD0PER+32,8); W(AUD0DAT+32,0x1234); W(AUD0DAT+32,0x5678);
    aga_run_cycles(a,8);
    CHECK(a->aud[2].cur_sample==0x34);
    aga_run_cycles(a,8);
    CHECK(a->aud[2].cur_sample==0x56);
    a500_destroy(m);
}

static void disk_roundtrip(int protect)
{
    a500 *m=a500_create();
    aga_t *a=m->aga;
    uint8_t *img=calloc(1,DD);
    CHECK(img);
    img[0]=0x5a;
    CHECK(!aga_disk_insert(a,0,img,DD,protect));
    free(img);
    aga_disk_cia_prb(a,0xff); aga_disk_cia_prb(a,0x77);
    W(DMACON,0x8210);
    aga_run_cycles(a,12);
    disk_drive_t *dr=&a->dsk->drv[0];
    CHECK(dr->mfm_valid && dr->pos==1);
    for (int i=0;i<544;++i) chip_wr16(a,2*i,dr->mfm[i]);
    dr->image[0]=0;
    dr->pos=0;
    W(DSKLEN,0xc220); W(DSKLEN,0xc220);
    aga_run_cycles(a,227*272);
    CHECK(dr->image[0]==(protect ? 0 : 0x5a));
    CHECK(dr->dirty==!protect && a->dsk->dskpt==1088);
    CHECK(R(INTREQR)&INTF_DSKBLK);
    // WORDSYNC drops the first sync word and returns the second.
    dr->pos=0;
    W(ADKCON,0x8400); W(DSKSYNC,0x4489);
    W(DSKLEN,0); W(DSKLEN,0x8001); W(DSKLEN,0x8001);
    aga_run_cycles(a,2*227);
    CHECK(chip_rd16(a,1088)==0x4489 && (R(INTREQR)&INTF_DSKSYN));
    CHECK(R(DSKBYTR)&0x8000);
    CHECK(!(R(DSKBYTR)&0x8000));
    dr->cyl=82;
    aga_run_cycles(a,227);
    CHECK(dr->mfm[2]==0xaaaa);
    a500_destroy(m);
}

static void pots(void)
{
    a500 *m=a500_create();
    aga_t *a=m->aga;
    CHECK(R(POTGOR)==0x0500);
    W(POTGO,0x5500); CHECK(R(POTGOR)==0x0500);
    W(POTGO,0xaa00); CHECK(!R(POTGOR));
    W(POTGO,0xff01); CHECK(R(POTGOR)==0x5500);
    W(POTGO,0); CHECK(!R(POTGOR));
    aga_run_cycles(a,227*12);
    CHECK(R(POTGOR)==0x0500);
    W(POTGO,1);
    CHECK(!R(POT0DAT) && !R(POT1DAT));
    W(POTGO,1);
    aga_run_cycles(a,227*4);
    CHECK(R(POT0DAT)==0x0404 && R(POT1DAT)==0x0404);
    aga_run_cycles(a,227*4);
    CHECK(!R(POT0DAT) && !R(POT1DAT));
    aga_run_cycles(a,227*255);
    CHECK(R(POT0DAT)==0xffff && R(POT1DAT)==0xffff);
    aga_run_cycles(a,227);
    CHECK(!R(POT0DAT) && !R(POT1DAT));
    W(POTGO,0xC301);
    aga_run_cycles(a,227*11);
    CHECK(R(POT0DAT)==0x0300 && R(POT1DAT)==0x0003);
    W(POTGO,1);
    CHECK(!R(POT0DAT) && !R(POT1DAT));
    aga_run_cycles(a,227*9);
    CHECK(R(POT0DAT)==0x0101 && R(POT1DAT)==0x0101);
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
    CHECK(a->grant.type == AGA_DMA_AUDIO && !a->aud_words[0]);
    CHECK((R(INTREQR)&INTF_AUD0) && !a->aud[0].playing);
    W(INTREQ,INTF_AUD0);
    aga_run_cycles(a,227);
    CHECK(a->grant.type == AGA_DMA_AUDIO && a->aud_words[0] == 1);
    CHECK(a->aud[0].playing == 0x1234);
    aga_run_cycles(a,160);
    CHECK(a->aud_words[0]==1 && a->aud[0].cur_sample==0x34);
    aga_run_cycles(a,67);
    CHECK(a->aud_words[0]==2 && a->grant.type==AGA_DMA_AUDIO);
    CHECK(!(R(INTREQR)&INTF_AUD0));
    a500_destroy(m);

    m=a500_create();
    a=m->aga;
    W(AUD0LEN,1); W(AUD0PER,34); W(DMACON,0x8201);
    aga_run_cycles(a,18);
    W(INTREQ,INTF_AUD0);
    aga_run_cycles(a,227+67);
    CHECK(a->aud_words[0]==1 && !(R(INTREQR)&INTF_AUD0));
    aga_run_cycles(a,1);
    CHECK(R(INTREQR)&INTF_AUD0);
    W(INTREQ,INTF_AUD0);
    aga_run_cycles(a,158);
    CHECK(a->aud_words[0]==1 && !(R(INTREQR)&INTF_AUD0));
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
    transfer(m,CPU00_WRITE,0xbfc400,0x1234,3);
    CHECK(m->cia[0].reload[0]%256==0x34 && m->cia[1].reload[0]%256==0x12);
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
    CHECK(R(DENISEID)==0x89ab);
    aga_run_cycles(a,227);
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

static void copper_timing(int ntsc, int enhanced)
{
    a500 *m = a500_model(ntsc, enhanced, 0);
    aga_t *a = m->aga;
    // Vertical restart fetches at 6,8 and compares against h=10.
    const uint16_t list[] = {
        0x000b,0xffff, COLOR00,0x123,       // suppressed MOVE
        0x0001,0xffff, 0x0141,0xfffe,       // SKIP followed by WAIT
        COLOR00+2,0x456,
        0x0101,0xffff, 0x003e,0x0000,       // register protection still stops
        COLOR00+4,0x789, 0xffff,0xfffe
    };
    for (unsigned i=0; i<sizeof list/2; ++i) chip_wr16(a,0x100+2*i,list[i]);
    W(COP1LCL,0x100); W(DMACON,0x8280);
    cop_vsync(a);
    for (int h=0; h<=16; ++h) {
        aga_run_cycles(a,1);
        int fetch = h==6 || h==8 || h==14 || h==16;
        CHECK((a->grant.type==AGA_DMA_COPPER)==fetch);
    }
    CHECK(a->grant.reg==0x1fe && !a->regs[COLOR00/2]);
    aga_run_line(a);
    CHECK(a->cop.state==COP_wait && !a->regs[COLOR00/2+1]);
    aga_run_cycles(a,70);
    CHECK(!a->regs[COLOR00/2+1]);
    aga_run_cycles(a,1);
    CHECK(a->regs[COLOR00/2+1]==0x456);
    aga_run_line(a);
    CHECK(a->cop.state==COP_stop && !a->regs[COLOR00/2+2]);

    // A CPU strobe cancels a pending SKIP even while DMA is suspended.
    W(COP2LCL,0x104); W(COPJMP1,0);
    aga_run_cycles(a,11);
    CHECK(a->cop.ignore_next);
    W(DMACON,0x80); W(COPJMP2,0);
    aga_run_cycles(a,12);
    CHECK(!a->regs[COLOR00/2] && !a->cop.ignore_next);
    W(DMACON,0x8080);
    aga_run_cycles(a,8);
    CHECK(a->regs[COLOR00/2]==0x123 && !a->slot_conflicts);
    // Suspend between words at the line end, strobe another list and
    // change its pointer while suspended. The old MOVE cannot complete.
    aga_run_line(a);
    aga_run_cycles(a,222);
    W(COPJMP1,0);
    aga_run_cycles(a,3);
    CHECK(a->cop.state==COP_read2);
    W(DMACON,DMAF_COPEN); W(COPJMP2,0); W(COP2LCL,0x200);
    chip_wr16(a,0x200,COLOR00); chip_wr16(a,0x202,0xabc);
    aga_run_line(a);
    CHECK(a->regs[COLOR00/2]==0x123);
    W(DMACON,0x8080);
    aga_run_cycles(a,7);
    CHECK(a->regs[COLOR00/2]==0xabc && !a->slot_conflicts);
    a500_destroy(m);
}

static void copper_blit_wait(int ecs, int planes, int end)
{
    a500 *m = a500_model(0,ecs,0);
    aga_t *a = m->aga;
    const uint16_t list[] = {
        0x4039,0xfffe, COLOR00,0xfff, BLTSIZE,0x41,
        0x0001,0x7ffe, COLOR00,0, 0xffff,0xfffe
    };
    for (unsigned i=0; i<sizeof list/2; ++i) chip_wr16(a,0x100+2*i,list[i]);
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0); W(BPLCON0,(planes<<12)|0x200);
    W(BLTCON0,0x09f0); W(BLTAFWM,0xffff); W(BLTALWM,0xffff);
    W(BLTAPTL,0x400); W(BLTDPTL,0x600); chip_wr16(a,0x400,0x1234);
    W(COPCON,2); W(COP1LCL,0x100); W(DMACON,0x87c0); W(COPJMP1,0);
    aga_run_cycles(a,64*227+67);
    CHECK(a->grant.reg==BLTSIZE && a->blt.busy && a->blt.startup==2);
    aga_run_cycles(a,1);
    CHECK(a->blt.startup==2 && a->regs[COLOR00/2]==0xfff);
    if (!planes) {
        aga_run_cycles(a,6); // Completion at h=73, final D still pending.
        CHECK(!a->blt.busy && a->blt.tail==2 && !chip_rd16(a,0x600));
        aga_run_cycles(a,1);
        CHECK(a->cop.state==COP_wait && !a->grant.type);
        aga_run_cycles(a,1);
        CHECK(a->grant.type==AGA_DMA_BLITTER && chip_rd16(a,0x600)==0x1234);
    }
    aga_run_cycles(a,end-a->hpos);
    CHECK(a->regs[COLOR00/2]==0xfff);
    aga_run_cycles(a,1);
    CHECK(!a->regs[COLOR00/2] && a->grant.type==AGA_DMA_COPPER);
    aga_run_line(a);
    CHECK(chip_rd16(a,0x600)==0x1234 && !a->slot_conflicts);
    a500_destroy(m);
}

static void copper_boundary(int enhanced)
{
    // Identical second WAIT. Moving the first by one slot determines
    // whether the second has reached compare when vpos rolls over.
    for (unsigned i=0;i<6;++i) {
        a500 *m=a500_model(0,enhanced,0);
        aga_t *a=m->aga;
        const uint16_t list[] = {
            0xff01,0xfffe, COLOR00,0xfff,
            0xffd9+2*i,0xfffe, 0x1001,0xfffe, COLOR00,0xf0f,
            0xffff,0xfffe
        };
        for (unsigned j=0;j<sizeof list/2;++j) chip_wr16(a,0x100+2*j,list[j]);
        W(COP1LCL,0x100); W(DMACON,0x8280); W(COPJMP1,0);
        aga_run_cycles(a,256*227+32);
        CHECK(a->regs[COLOR00/2]==(i<2 ? 0xf0f : 0xfff));
        aga_run_cycles(a,16*227);
        CHECK(a->regs[COLOR00/2]==(i<5 ? 0xf0f : 0xfff));
        CHECK(!a->slot_conflicts);
        a500_destroy(m);
    }
}

static void denise_limits(void)
{
    a500 *m=a500_create();
    aga_t *a=m->aga;
    W(DIWSTRT,0x2cff); W(DIWSTOP,0x2c61);
    aga_run_cycles(a,44*227);
    for (unsigned stop=455;stop<=456;++stop) {
        aga_run_cycles(a,134);
        W(DIWSTOP,0x2c00 | (stop&255));
        aga_run_line(a);
        aga_run_cycles(a,8);
        W(DIWSTOP,0x2c61);
        CHECK((a->pf.line_start<0)==(stop==456));
        aga_run_line(a);
    }
    for (unsigned start=0;start<=11;++start) {
        aga_run_cycles(a,134);
        W(DIWSTRT,0x2c00 | start);
        aga_run_line(a);
        aga_run_cycles(a,8);
        W(DIWSTRT,0x2cff);
        CHECK(a->pf.line_start==(start>=2 && start<10 ? (int)start*4 : 255*4));
        aga_run_line(a);
    }
    a500_destroy(m);
}

static void vertical_request(void)
{
    a500 *m=a500_create();
    aga_t *a=m->aga;
    state00 s={.pc=0xf80000,.sr=0x2700,.ssp=0x1000,.ir=0x4e72,.next=0x2700};
    cpu00_seed(m->cpu,&s);
    CHECK(cpu00_step(m->cpu)==4 && cpu00_stopped(m->cpu));
    W(INTREQ,0x7fff); W(INTENA,0xc020);
    aga_run_cycles(a,313*227-a->hpos-1);
    CHECK(cpu00_step(m->cpu)==2 && !a->vpos && !a->hpos);
    CHECK(a->ipl==3 && !m->pins && m->vertb_ack_due==m->cck+21);
    for (int i=0;i<5;++i) CHECK(cpu00_step(m->cpu)==2 && !m->pins);
    CHECK(cpu00_step(m->cpu)==2 && m->pins==3);
    transfer(m,CPU00_WRITE,0xdff09c,0x20,3);
    CHECK(cpu00_step(m->cpu)==2 && !m->vertb_ack_due && !m->pins);
    transfer(m,CPU00_WRITE,0xdff09c,0x8020,3);
    for (int i=0;i<4;++i) cpu00_step(m->cpu);
    CHECK(m->pins==3 && !m->vertb_ack_due);
    a500_destroy(m);
}

static void copper_wrap(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    const uint16_t list[] = {0x0301,0x7ffe, COLOR00,0xf00, 0xffff,0xfffe};
    for (unsigned i=0; i<sizeof list/2; ++i) chip_wr16(a,0x100+2*i,list[i]);
    aga_run_cycles(a,255*227);
    W(COP1LCL,0x100); W(DMACON,0x82c0);
    W(BLTCON0,0x01ff); W(BLTDPTL,0x800); W(BLTSIZE,0x100);
    W(COPJMP1,0);
    aga_run_line(a);
    CHECK(a->cop.state==COP_bltwait);
    for (int i=0; i<3; ++i) aga_run_line(a);
    CHECK(!a->blt.busy && !a->regs[COLOR00/2] && a->cop.state==COP_wait);
    aga_run_line(a);
    CHECK(a->regs[COLOR00/2]==0xf00 && !a->slot_conflicts);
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

// A poll on every colour clock must partition the same collisions
// without changing the raster or causing a second DMA transfer.
static void collision_sweep(unsigned mode)
{
    uint32_t reference[AGA_OUT_W], pt = 0;
    uint16_t expected = 0;
    for (int poll=0; poll<2; ++poll) {
        a500 *m = a500_board(0,2*CHIP,1,0,0);
        aga_t *a = m->aga;
        W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
        W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
        W(BPLCON0,mode); W(BPLCON1,0x21); W(BPLCON2,0x24);
        W(CLXCON,0x41); W(BPL1PTL,0x100);
        W(COLOR00,0x123); W(COLOR00+2,0xf00);
        for (int i=0; i<80; ++i) chip_wr16(a,0x100+2*i,0xaaaa);
        W(DMACON,0x8300);
        aga_run_cycles(a,44*227);
        (void)R(CLXDAT);
        for (int n=0; n<=2; n+=2) {
            W(SPR0POS+8*n,0x2c60); W(SPR0CTL+8*n,0x2d00);
            W(SPR0DATA+8*n,0xffff);
        }
        uint16_t seen = 0;
        for (int h=0; h<227; ++h) {
            if (h==110) W(COLOR00+2,0x0f0);
            if (h==127) W(CLXCON,0x40);
            if (h==150) W(BPLCON1,0x32);
            if (poll) seen |= R(CLXDAT);
            aga_run_cycles(a,1);
        }
        seen |= R(CLXDAT);
        CHECK((seen&0x201)==0x201);
        const uint32_t *line = aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
        if (!poll) {
            expected = seen;
            pt = a->pf.bplpt[0];
            for (int x=0; x<AGA_OUT_W; ++x) reference[x] = line[x];
        } else {
            CHECK(seen==expected && pt==a->pf.bplpt[0]);
            for (int x=0; x<AGA_OUT_W; ++x) CHECK(line[x]==reference[x]);
        }
        a500_destroy(m);
    }
}

static void manual_collision_reads(int ntsc, int ecs)
{
    a500 *m = a500_board(ntsc,ecs ? 2*CHIP : CHIP,ecs,0,0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(BPLCON0,0x1200); W(CLXCON,0x41);
    while (a->vpos<44) aga_run_line(a);
    aga_run_cycles(a,78);
    W(BPL1DAT,0x8001);
    // Lit lores pixels 167 and 182. At h=91 the second is still ahead.
    aga_run_cycles(a,5);
    CHECK(R(CLXDAT)==0x8000);
    aga_run_cycles(a,1);
    CHECK(transfer(m,CPU00_READ,0xdff00f,0,1)==1);
    CHECK(R(CLXDAT)==0x8000);
    aga_run_cycles(a,7);
    CHECK(R(CLXDAT)==0x8000);
    aga_run_cycles(a,1);
    CHECK(R(CLXDAT)==0x8001);
    aga_run_line(a);
    CHECK(R(CLXDAT)==0x8000);
    // The cursor resets on wrap. Read a fresh overlap through Moira.
    aga_run_cycles(a,78);
    W(BPL1DAT,0x8000);
    aga_run_cycles(a,10);
    state00 s = {.pc=0xf80000,.sr=0x2700,.ssp=0x1000,.ir=0x3010,.next=0x4e71};
    s.a[0] = 0xdff00e; // MOVE.W (A0),D0
    cpu00_seed(m->cpu,&s);
    CHECK(cpu00_step(m->cpu)>0);
    cpu00_get(m->cpu,&s);
    CHECK(s.d[0]==0x8001 && R(CLXDAT)==0x8000);
    aga_run_line(a);
    CHECK(R(CLXDAT)==0x8000 && !a->pf.bplpt[0]);
    a500_destroy(m);
}

// A CLXDAT read consumes only the pixels already crossed by the beam.
static void collision_reads(int ecs, int ham)
{
    a500 *m = a500_board(0, ecs ? 2*CHIP : CHIP, ecs, 0, 0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    W(BPLCON0,ham ? 0x6a00 : 0x1200);
    W(BPLCON2,0x24); W(CLXCON,0x41);
    W(COLOR00,0x123); W(COLOR00+2,0x456);
    W(BPL1PTL,0x100);
    chip_wr16(a,0x100+8,0xffff);
    W(DMACON,0x8300);
    aga_run_cycles(a,44*227);
    (void)R(CLXDAT);
    for (int n=0; n<=4; n+=2) {
        W(SPR0POS+8*n,0x2c60); W(SPR0CTL+8*n,0x2d00);
        W(SPR0DATA+8*n,n==4 ? 0 : 0xffff);
    }
    aga_run_cycles(a,95);
    CHECK(R(CLXDAT)==0x8000);
    aga_run_cycles(a,20);
    uint32_t pt = a->pf.bplpt[0];
    CHECK((R(CLXDAT)&0x201)==0x201);
    CHECK(R(CLXDAT)==0x8000);
    CHECK(a->pf.fetch_active && a->pf.bplpt[0]==pt);
    W(COLOR00,0x789);
    W(SPR0POS,0x2ca0); W(SPR0POS+32,0x2ca0); W(SPR0DATA+32,0xffff);
    aga_run_cycles(a,40);
    CHECK(R(CLXDAT)==0x8000);
    aga_run_cycles(a,25);
    CHECK((R(CLXDAT)&0x7e01)==0x400);
    aga_run_line(a);
    CHECK(R(CLXDAT)==0x8000);
    CHECK(a->pf.bplpt[0]==0x128);
    const uint32_t *line = aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
    CHECK(line[0]==0x112233 && line[790]==0x778899);
    a500_destroy(m);
}

static void sprite_revision(int agnus, int denise)
{
    a500 *m=a500_board(0,agnus ? 2*CHIP : CHIP,denise,0,0);
    aga_t *a=m->aga;
    W(SPR0POS,0x2c60); W(SPR0CTL,0x2d70);
    CHECK(a->spr[0].vstart==44+512*agnus);
    CHECK(a->spr[0].vstop==45+512*agnus);
    CHECK(a->spr[0].xpos==768+2*denise);
    W(SPR0DATA,0xffff);
    spr_build_line(a,1);
    int x=768+2*denise+36;
    CHECK(!a->sprclx[x-1] && a->sprclx[x] && a->sprclx[x+63] && !a->sprclx[x+64]);
    a500_destroy(m);
}

static void sprite_timing(int ecs, int collisions)
{
    a500 *m = a500_board(0, ecs ? 2*CHIP : CHIP, ecs, 0, 0);
    aga_t *a = m->aga;
    a->cfg.collisions = collisions;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    W(BPLCON0,0x1200); W(BPLCON2,0x24);
    W(COLOR00+34,0xf00); W(COLOR00+42,0x0f0);
    W(BPL1PTL,0x100);
    for (int i=0; i<80; ++i) chip_wr16(a,0x100+2*i,0xffff);
    W(DMACON,0x8300);
    aga_run_cycles(a,44*227);
    // The first pair is attached. Change the odd CTL once the beam
    // has passed it, then reuse the pair farther to the right.
    for (int i=0; i<2; ++i) {
        W(SPR0POS+8*i,0x2c60); W(SPR0CTL+8*i,0x2d00+128*i);
        W(SPR0DATB+8*i,0); W(SPR0DATA+8*i,0xffff);
    }
    aga_run_cycles(a,130);
    W(SPR0CTL+8,0x2d00);
    W(SPR0POS,0x2ca0); W(SPR0POS+8,0x2ca0); W(SPR0DATA+8,0xffff);
    aga_run_line(a);
    const uint32_t *line = aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
    CHECK(line[250]==0x00ff00 && line[510]==0xff0000);
    if (collisions) {
        // Only sprite 1 and sprite 2 overlap. Changing ENSP1 after
        // their overlap must neither create nor erase a collision.
        W(SPR0CTL,0);
        W(SPR0POS+8,0x2d60);
        W(SPR0POS+16,0x2d60); W(SPR0DATA+16,0xffff);
        for (int enabled=0; enabled<2; ++enabled) {
            W(CLXCON,enabled<<12);
            (void)R(CLXDAT);
            aga_run_cycles(a,135);
            W(CLXCON,(!enabled)<<12);
            aga_run_line(a);
            CHECK((R(CLXDAT)&0x200)==(enabled<<9));
            CHECK(R(CLXDAT)==0x8000);
        }
        W(CLXCON,0x40);
        aga_run_cycles(a,218);
        W(BPLCON0,0x0200);
        aga_run_line(a);
        CHECK(R(CLXDAT)&1);
    }
    a500_destroy(m);
}

static void mixed_reload(int ecs)
{
    a500 *m = a500_board(0,ecs ? 2*CHIP : CHIP,ecs,0,0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    W(BPLCON0,0x2200);
    W(COLOR00+4,0x0f0); W(COLOR00+6,0xfff);
    W(BPL1PTL,0x100); W(BPL1PTL+4,0x200);
    for (int i=0;i<20;++i) chip_wr16(a,0x200+2*i,0xffff);
    W(DMACON,0x8300);
    aga_run_cycles(a,44*227+78);
    unsigned pt=a->pf.bplpt[0];
    W(BPL1DAT,0xffff);
    CHECK(a->pf.bplpt[0]==pt);
    aga_run_line(a);
    const uint32_t *line=aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
    CHECK(line[173]==0x00ff00 && line[174]==0xffffff);
    CHECK(line[205]==0xffffff && line[206]==0x00ff00);
    CHECK(a->pf.bplpt[0]==0x128 && a->pf.bplpt[1]==0x228);
    a500_destroy(m);
}

static void denise_timing(int ecs)
{
    a500 *m = a500_board(0, ecs ? 2*CHIP : CHIP, ecs, 0, 0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2c60);
    W(COLOR00,0); W(COLOR00+2,0xf00); W(COLOR00+4,0x0f0); W(COLOR00+6,0xfff);
    W(BPLCON0,0x2200); W(BPLCON1,0x80);
    W(BPL1DAT+2,0xcccc);
    aga_run_cycles(a,44*227+78);
    W(BPL1DAT,0xcccc);
    aga_run_cycles(a,4);
    W(BPLCON0,0x1200);
    W(BPL1DAT+2,0);
    aga_run_line(a);
    const uint32_t *line = aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
    // The even group loads first. The later odd group overlaps its tail.
    CHECK(line[157]==0 && line[158]==0x00ff00 && line[162]==0);
    CHECK(line[174]==0xffffff && line[190]==0xff0000 && line[206]==0);
    CHECK(!a->pf.bplpt[0] && !a->pf.bplpt[1]);
    aga_run_line(a);
    CHECK(line[AGA_OUT_W+174]==0);
    W(BPLCON1,0); W(BPL1PTL,0x100);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    for (int i=0; i<100; ++i) chip_wr16(a,0x100+2*i,0xffff);
    W(DMACON,0x8300);
    aga_run_cycles(a,190);
    W(DIWSTOP,0x2c80);
    aga_run_line(a);
    line += 2*AGA_OUT_W;
    CHECK(line[550]==0xff0000 && !line[610]);
    aga_run_line(a);
    CHECK(line[AGA_OUT_W+610]==0xff0000);
    // Moving the stop behind the beam misses this line's comparison.
    aga_run_cycles(a,184);
    W(DIWSTOP,0x2c60);
    aga_run_line(a);
    CHECK(line[2*AGA_OUT_W+650]==0xff0000);
    W(DIWSTRT,0x2ca0);
    aga_run_line(a);
    aga_run_line(a);
    CHECK(line[3*AGA_OUT_W+130]==0xff0000);
    CHECK(!line[4*AGA_OUT_W+130]);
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

static void revisions(int agnus, int denise, int copper_write)
{
    a500 *m = a500_board(0, agnus ? 2*CHIP : CHIP, denise, 0, 0);
    aga_t *a = m->aga;
    CHECK((R(VPOSR) & 0x7f00) == (agnus ? 0x2000 : 0));
    CHECK(R(DENISEID) == (denise ? 0xfc : 0xffff));
    const uint16_t writes[] = {
        DIWSTRT,0x2c81, DIWSTOP,0x2cc1, DIWHIGH,0x2121,
        FMODE,3, BPLCON4,0xffff, BPLCON3,0xe235, COLOR00,0xabc,
        BPL1PTH+24,1, BPL1DAT+12,0xffff, BPLCON0,0x7851,
        0xffff,0xfffe
    };
    for (unsigned i=0; i<sizeof writes/2; i+=2) {
        if (copper_write) {
            chip_wr16(a, 0x100+i*2, writes[i]);
            chip_wr16(a, 0x102+i*2, writes[i+1]);
        } else if (writes[i] != 0xffff)
            transfer(m, CPU00_WRITE, 0xdff000+writes[i], writes[i+1], 3);
    }
    if (copper_write) {
        W(COP1LCL,0x100); W(DMACON,0x8280); W(COPJMP1,0);
        aga_run_line(a);
    }
    CHECK(a->pf.diw_vstart == (agnus ? 0x12c : 0x2c));
    CHECK(a->pf.diw_hstart == (denise ? 0x181 : 0x81)*4);
    CHECK(a->pf.diw_vstop == 0x12c && a->pf.diw_hstop == 0x1c1*4);
    CHECK(!a->pf.fmode && !a->regs[BPLCON4/2] && !a->pf.bplpt[6]);
    CHECK(!a->regs[(BPL1DAT+12)/2] && a->pf.planes == 6);
    CHECK(!(a->pf.bplcon0 & BPLCON0_BPU3));
    CHECK(!!(a->pf.bplcon0 & BPLCON0_SHRES) == (agnus && denise));
    CHECK(a->regs[BPLCON3/2] == (denise ? 0x35 : 0));
    CHECK(a->color[0] == 0xaabbcc && !a->color[224]);
    W(BLTCON0,0x0100); W(BLTCON0L,0xff);
    W(BLTDPTL,0x400); W(BLTSIZV,2); W(BLTSIZH,65);
    CHECK(a->blt.busy == agnus);
    if (agnus) {
        W(DMACON,0x8240);
        aga_run_cycles(a, 500);
        CHECK(!a->blt.busy && chip_rd16(a,0x502) == 0xffff && !chip_rd16(a,0x504));
        W(BLTSIZV,0); W(BLTSIZH,0);
        CHECK(a->blt.width == 2048 && a->blt.rows == 32768);
    }
    a500_destroy(m);
}

static void programmable(void)
{
    a500 *m = a500_board(0, 4*CHIP, 1, 0, 0);
    aga_t *a = m->aga;
    chip_wr16(a,0x1ffffe,0x4567);
    CHECK(!chip_rd16(a,0xffffe) && chip_rd16(a,0x3ffffe) == 0x4567);
    W(HTOTAL,199); W(VTOTAL,298); W(VBSTRT,290); W(VBSTOP,20);
    W(HBSTRT,180); W(HBSTOP,50); W(HSSTRT,12); W(HSSTOP,18);
    W(VSSTRT,4); W(VSSTOP,6);
    W(COLOR00,0xf00);
    W(BEAMCON0, BEAMCON0_DISPLAYPAL | BEAMCON0_VARBEAMEN |
      BEAMCON0_VARVBEN | BEAMCON0_VARHSYEN | BEAMCON0_VARVSYEN);
    CHECK(a->maxhpos == 227);
    aga_run_frame(a);
    CHECK(a->maxhpos == 200 && aga_lines_per_frame(a) == 300);
    CHECK(a->vblank_end == 20 && a->timing.hs == 12 && a->timing.vs == 4);
    // A ten-clock ROM loop samples the programmed sync edges via CIA TOD.
    state00 s = {.pc=0xfc0000, .ir=0x60fe, .next=0x4e71, .sr=0x2700};
    m->rom[0] = 0x60; m->rom[1] = 0xfe;
    cpu00_seed(m->cpu, &s);
    for (int i=0;i<159;++i) CHECK(cpu00_step(m->cpu) == 10);
    CHECK(a->vpos == 3 && m->cia[0].tod == 0 && m->cia[1].tod == 4);
    CHECK(cpu00_step(m->cpu) == 10 && m->cia[0].tod == 1);
    for (int i=0;i<3;++i) CHECK(cpu00_step(m->cpu) == 10);
    CHECK(m->cia[1].tod == 5);
    W(BEAMCON0,BEAMCON0_DISPLAYPAL);
    aga_run_frame(a);
    const uint32_t *fb = aga_framebuffer(a);
    CHECK(aga_last_frame_cck(a) == 60000 && a->completed_height == 279);
    CHECK(!fb[10] && fb[100] == 0xff0000 && !fb[700] && !fb[275*AGA_OUT_W+100]);
    CHECK(a->maxhpos == 227 && aga_lines_per_frame(a) == 313);
    a500_destroy(m);
}

static void superhires(void)
{
    a500 *m = a500_board(0,2*CHIP,1,0,0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    W(BPLCON0,0x2241); W(BPLCON3,0x20);
    W(COLOR00,0xfff);
    W(COLOR00+2*9,0xc03); // pixels 1,1,2,2 select register 9
    W(BPL1PTL,0x100); W(BPL1PTL+4,0x200);
    for (int i=0;i<160;i+=2) {
        chip_wr16(a,0x100+i,0xcccc);
        chip_wr16(a,0x200+i,0x3333);
    }
    W(DMACON,0x8300);
    W(COLOR00+2*21,0x0f0);
    W(BPLCON2,0x24);
    aga_run_cycles(a,44*227);
    W(SPR0POS,0x2c70); W(SPR0CTL,0x2d00);
    W(SPR0DATB,0); W(SPR0DATA,0xffff);
    aga_run_line(a);
    const uint32_t *line = aga_framebuffer_live(a)+(44-AGA_OUT_TOP)*AGA_OUT_W;
    CHECK(!line[0] && a->pf.bplpt[0] == 0x1a0 && a->pf.bplpt[1] == 0x2a0);
    CHECK(line[400] == 0xff0000 && line[401] == 0xff);
    int green = 0;
    for (int i=0;i<AGA_OUT_W;++i) green += line[i] == 0xff00;
    CHECK(green == 16);
    a500_destroy(m);
}

static void beam_rollover(int ecs)
{
    a500 *m = a500_model(0,ecs,0);
    aga_t *a = m->aga;
    aga_run_cycles(a,256*227);
    CHECK(a->vpos==256 && !a->hpos);
    CHECK(!(R(VPOSR)&1) && R(VHPOSR)==0xff00);
    aga_run_cycles(a,5);
    CHECK((R(VPOSR)&1) && R(VHPOSR)==5);
    a500_destroy(m);
}

static void copper_mask(void)
{
    a500 *m=a500_create();
    aga_t *a=m->aga;
    state00 s={.pc=0xf80000,.sr=0x2700,.ssp=0x1000,.ir=0x4e72,.next=0x2700};
    cpu00_seed(m->cpu,&s);
    CHECK(cpu00_step(m->cpu)==4 && cpu00_stopped(m->cpu));
    W(INTENA,0xc800);
    transfer(m,CPU00_WRITE,0xdff09c,0x8800,3);
    for (int i=0;i<6;++i) cpu00_step(m->cpu);
    CHECK(m->pins==5);
    chip_wr16(a,0x100,INTENA); chip_wr16(a,0x102,0x0800);
    chip_wr16(a,0x104,0xffff); chip_wr16(a,0x106,0xfffe);
    W(COP1LCL,0x100); W(DMACON,0x8280); W(COPJMP1,0);
    for (int i=0;i<80 && a->ipl;++i) cpu00_step(m->cpu);
    CHECK(!a->ipl && m->pins==5);
    for (int i=0;i<3;++i) CHECK(cpu00_step(m->cpu)==2 && m->pins==5);
    CHECK(cpu00_step(m->cpu)==2 && !m->pins);
    a500_destroy(m);
}

static void request_delay(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    state00 s = {.pc=0xf80000, .sr=0x2700, .ssp=0x1000, .ir=0x4e72, .next=0x2700};
    cpu00_seed(m->cpu,&s);
    CHECK(cpu00_step(m->cpu)==4 && cpu00_stopped(m->cpu));
    W(INTENA,0xe800);
    transfer(m,CPU00_WRITE,0xdff09c,0x8800,3);
    CHECK(a->ipl==5 && !m->pins);
    for (int i=0;i<2;++i) CHECK(cpu00_step(m->cpu)==2 && !m->pins);
    transfer(m,CPU00_WRITE,0xdff09c,0xa000,3);
    CHECK(a->ipl==6 && !m->pins);
    CHECK(cpu00_step(m->cpu)==2 && !m->pins);
    CHECK(cpu00_step(m->cpu)==2 && m->pins==5);
    CHECK(cpu00_step(m->cpu)==2 && m->pins==5);
    CHECK(cpu00_step(m->cpu)==2 && m->pins==6);
    transfer(m,CPU00_WRITE,0xdff09c,0x2800,3);
    CHECK(!m->pins);
    transfer(m,CPU00_WRITE,0xdff09c,0x8800,3);
    transfer(m,CPU00_WRITE,0xdff09c,0x0800,3);
    for (int i=0;i<6;++i) CHECK(cpu00_step(m->cpu)==2 && !m->pins);
    // A cancelled level 5 cannot emerge under a still pending level 6.
    transfer(m,CPU00_WRITE,0xdff09c,0x8800,3);
    CHECK(cpu00_step(m->cpu)==2);
    transfer(m,CPU00_WRITE,0xdff09c,0xa000,3);
    transfer(m,CPU00_WRITE,0xdff09c,0x0800,3);
    for (int i=0;i<3;++i) CHECK(cpu00_step(m->cpu)==2 && !m->pins);
    CHECK(cpu00_step(m->cpu)==2 && m->pins==6);
    a500_destroy(m);
}

// Start at different offsets in a real, repeating lores fetch group.
// A channel-free blit must not steal or advance a bitplane transfer.
static void start_contention(int ecs, int planes, int h, int cycles)
{
    a500 *m = a500_model(0,ecs,0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    W(BPLCON0,(planes<<12)|0x200);
    W(DMACON,0x8740);
    aga_run_cycles(a,44*227+h);
    W(BLTCON0,0); W(BLTSIZE,0x41);
    for (int i=0; i<cycles; ++i) {
        CHECK(a->blt.busy);
        aga_run_cycles(a,1);
        CHECK(!a->grant.type || a->grant.type==AGA_DMA_BITPLANE);
        if (!i && planes>=2 && h==127)
            CHECK(a->grant.type==AGA_DMA_BITPLANE && a->blt.startup==1);
    }
    CHECK(!a->blt.busy);
    aga_run_cycles(a,2);
    CHECK(!(R(INTREQR)&INTF_BLIT));
    aga_run_cycles(a,1);
    CHECK(R(INTREQR)&INTF_BLIT);
    aga_run_line(a);
    for (int i=0; i<planes; ++i) CHECK(a->pf.bplpt[i]==40);
    CHECK(!a->slot_conflicts);
    a500_destroy(m);
}

static void dma_start_contention(void)
{
    // Neither a transfer schedule nor a four-phase line shares the
    // channel-free area startup rule. Start on a plane-2 slot.
    for (int ch=0; ch<16; ++ch) {
        a500 *m = a500_create();
        aga_t *a = m->aga;
        W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
        W(DDFSTRT,0x38); W(DDFSTOP,0xd0); W(BPLCON0,0x2200);
        W(DMACON,0x8340);
        aga_run_cycles(a,44*227+127);
        W(BLTCON0,ch<<8);
        if (!ch) W(BLTCON1,BLTCON1_LINE);
        W(BLTSIZE,ch ? 0x41 : 0x42);
        aga_run_cycles(a,1);
        CHECK(a->grant.type==AGA_DMA_BITPLANE && a->blt.startup==2);
        aga_run_cycles(a,1);
        CHECK(!a->grant.type && a->blt.startup==1);
        a500_destroy(m);
    }
}

// D, BBUSY and Paula have independent timing. Check that a subsequent
// BLTSIZE cannot overwrite a suspended final destination.
static void final_write(int enhanced)
{
    a500 *m = a500_model(0,enhanced,0);
    aga_t *a = m->aga;
    aga_run_cycles(a,60);
    W(DMACON,0x8240);
    W(BLTCON0,0x01ff); W(BLTDPTL,0x400); W(BLTSIZE,0x41);
    aga_run_cycles(a,4);
    CHECK(!a->blt.busy && !chip_rd16(a,0x400));
    W(DMACON,DMAF_BLTEN);
    W(BLTCON0,0x01f0); W(BLTADAT,0x1357);
    W(BLTAFWM,0xffff); W(BLTALWM,0xffff);
    W(BLTDPTL,0x600); W(BLTSIZE,0x41);
    aga_run_cycles(a,2);
    CHECK(!(R(INTREQR)&INTF_BLIT));
    aga_run_cycles(a,1);
    CHECK((R(INTREQR)&INTF_BLIT) && a->blt.busy && !chip_rd16(a,0x400));
    W(INTREQ,INTF_BLIT); W(DMACON,0x8040);
    aga_run_cycles(a,1);
    CHECK(!a->grant.type);
    aga_run_cycles(a,1);
    CHECK(a->grant.addr==0x400 && chip_rd16(a,0x400)==0xffff);
    aga_run_cycles(a,2);
    CHECK(!a->blt.busy && !chip_rd16(a,0x600));
    aga_run_cycles(a,2);
    CHECK(chip_rd16(a,0x600)==0x1357 && !(R(INTREQR)&INTF_BLIT));
    aga_run_cycles(a,1);
    CHECK((R(INTREQR)&INTF_BLIT) && !a->slot_conflicts);
    a500_destroy(m);
}

static void line_texture(void)
{
    a500 *m = a500_create();
    aga_t *a = m->aga;
    aga_run_cycles(a,60);
    W(DMACON,0x8240);
    W(BLTCON0,0x07cc); // copy B, with B and C DMA
    W(BLTCON1,BLTCON1_LINE);
    W(BLTBPTL,0x404); W(BLTBMOD,0xfffc);
    W(BLTCPTL,0x600); W(BLTDPTL,0x800);
    chip_wr16(a,0x404,0x0001);
    chip_wr16(a,0x400,0x0000);
    chip_wr16(a,0x600,0xffff);
    W(BLTSIZE,0x82);
    aga_run_cycles(a,3);
    CHECK(a->grant.reg==BLTBDAT && a->grant.addr==0x404);
    aga_run_cycles(a,1);
    CHECK(a->grant.reg==BLTCDAT && a->grant.addr==0x600);
    aga_run_cycles(a,2);
    CHECK(a->grant.reg==BLTDDAT && chip_rd16(a,0x800)==0xffff);
    aga_run_cycles(a,1);
    CHECK(a->grant.reg==BLTBDAT && a->grant.addr==0x400);
    aga_run_cycles(a,3);
    CHECK(a->grant.reg==BLTDDAT && !chip_rd16(a,0x600));
    CHECK(!a->blt.busy && !a->blt.tail && !(R(INTREQR)&INTF_BLIT));
    aga_run_cycles(a,3);
    CHECK((R(INTREQR)&INTF_BLIT) && !a->slot_conflicts);
    a500_destroy(m);
}

static void fill_slots(void)
{
    for (int mask=1; mask<16; mask+=2) {
        a500 *m = a500_create();
        aga_t *a = m->aga;
        aga_run_cycles(a,60);
        W(DMACON,0x8240);
        W(BLTCON0,(mask<<8)|0xff); W(BLTCON1,BLTCON1_IFE|BLTCON1_DESC);
        W(BLTDPTL,0x402); W(BLTSIZE,0x42);
        // Without C, fill adds an idle phase after the destination.
        int period = (mask&4) ? 4 : 3;
        for (int h=0; h<2+2*period; ++h) {
            aga_run_cycles(a,1);
            int d = h==1+2*period-!(mask&2);
            CHECK((a->grant.type==AGA_DMA_BLITTER && a->grant.reg==BLTDDAT)==d);
            if (d) CHECK(a->grant.addr==0x402);
        }
        CHECK(!a->blt.busy);
        aga_run_cycles(a,2);
        CHECK(a->grant.type==AGA_DMA_BLITTER && a->grant.addr==0x400);
        a500_destroy(m);
    }
}

static void channels(void)
{
    static const char *order[] = {
        "--","-D","-C","-CD","-B-","-BD","-BC","-BCD",
        "A-","AD","AC","ACD","AB-","ABD","ABC","ABCD"
    };
    const unsigned regs[] = {BLTADAT,BLTBDAT,BLTCDAT,BLTDDAT};
    for (int ch=0; ch<16; ++ch) {
        a500 *m = a500_create();
        aga_t *a = m->aga;
        aga_run_cycles(a,60);
        W(DMACON,0x8240);
        W(BLTCON0,(ch<<8)|0xff);
        W(BLTDPTL,0x400);
        W(BLTSIZE,0x42);
        for (int i=0; i<2; ++i) {
            aga_run_cycles(a,1);
            CHECK(!a->grant.type);
        }
        for (int word=0; word<2; ++word) {
            for (const char *p=order[ch]; *p; ++p) {
                aga_run_cycles(a,1);
                if (*p=='-' || (*p=='D' && !word)) CHECK(!a->grant.type);
                else CHECK(a->grant.type==AGA_DMA_BLITTER && a->grant.reg==regs[*p-'A']);
            }
        }
        CHECK(!a->blt.busy && !(R(INTREQR) & INTF_BLIT));
        if (ch&1) {
            aga_run_cycles(a,1);
            CHECK(!a->grant.type && !chip_rd16(a,0x402));
            aga_run_cycles(a,1);
            CHECK(a->grant.type==AGA_DMA_BLITTER && a->grant.addr==0x402);
            CHECK(chip_rd16(a,0x400)==0xffff && chip_rd16(a,0x402)==0xffff);
        }
        aga_run_cycles(a,(ch&1) ? 1 : 3);
        CHECK((R(INTREQR) & INTF_BLIT) && !a->slot_conflicts);
        a500_destroy(m);
    }
}

static void fetch_slots(int ntsc, int hires, int planes)
{
    a500 *m = a500_model(ntsc,0,0);
    aga_t *a = m->aga;
    W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
    W(DDFSTRT,0x38); W(DDFSTOP,0xd0);
    W(BPLCON0,(hires<<15)|(planes<<12)|0x200);
    W(DMACON,0x8300);
    for (int i=0; i<44; ++i) aga_run_line(a);
    const char *order = hires ? "4231" : "84627351";
    int period = hires ? 4 : 8;
    for (int h=0; h<227; ++h) {
        aga_run_cycles(a,1);
        if (h>=3 && h<=9 && (h&1)) CHECK(a->grant.type==AGA_DMA_REFRESH);
        else if (h>=60 && h<220 && order[(h-60)%period]-'0'<=planes) {
            int plane = order[(h-60)%period]-'1';
            CHECK(a->grant.type==AGA_DMA_BITPLANE && a->grant.reg==BPL1DAT+2*plane);
            CHECK(a->grant.addr==2*((h-60)/period));
        } else CHECK(!a->grant.type);
    }
    for (int i=0; i<planes; ++i) CHECK(a->pf.bplpt[i]==(hires ? 80 : 40));
    CHECK(!a->slot_conflicts);
    a500_destroy(m);
}

static void late_fetch(void)
{
    for (int tail=0; tail<2; ++tail) {
        a500 *m = a500_create();
        aga_t *a = m->aga;
        W(DIWSTRT,0x2c81); W(DIWSTOP,0x2cc1);
        W(DDFSTRT,0x38); W(DDFSTOP,0xd8);
        W(BPLCON0,0x2200); W(DMACON,0x8300);
        aga_run_cycles(a,44*227+(tail ? 227 : 64));
        if (!tail) W(BPLCON0,0x0200);
        CHECK(a->pf.bplpt[0]==(tail ? 40 : 0));
        W(BPL1PTL,0x400);
        chip_wr16(a,0x400,0x1357);
        aga_run_cycles(a,tail ? 1 : 4);
        CHECK(a->grant.type==AGA_DMA_BITPLANE && a->grant.addr==0x400);
        CHECK(a->bus_word==0x1357 && a->pf.bplpt[0]==0x402 && !a->slot_conflicts);
        a500_destroy(m);
    }
}

int a500_tests(void)
{
    for (int enhanced=0; enhanced<2; ++enhanced) {
        memory(enhanced);
        beam_rollover(enhanced);
        fields(0, enhanced);
        fields(1, enhanced);
        copper(enhanced);
        copper_timing(0,enhanced);
        copper_timing(1,enhanced);
    }
    for (int ecs=0; ecs<2; ++ecs) {
        copper_blit_wait(ecs,0,80);
        copper_blit_wait(ecs,2,80);
        copper_blit_wait(ecs,4,84);
    }
    copper_wrap();
    copper_boundary(0); copper_boundary(1);
    denise_limits(); vertical_request();
    for (int ecs=0; ecs<2; ++ecs) {
        start_contention(ecs,0,127,4);
        start_contention(ecs,2,127,4);
        start_contention(ecs,2,126,5);
        start_contention(ecs,3,129,5);
        start_contention(ecs,3,127,6);
        start_contention(ecs,4,127,6);
    }
    dma_start_contention();
    final_write(0);
    final_write(1);
    line_texture();
    fill_slots();
    channels();
    late_fetch();
    for (int n=0; n<2; ++n)
        for (int h=0; h<2; ++h)
            for (int p=1; p<=(h ? 4 : 6); ++p) fetch_slots(n,h,p);
    for (int ecs=0; ecs<2; ++ecs) {
        sprite_revision(ecs,0); sprite_revision(ecs,1);
        for (int clx=0; clx<2; ++clx) sprite_timing(ecs,clx);
    }
    for (int ecs=0; ecs<2; ++ecs)
        for (int ham=0; ham<2; ++ham) collision_reads(ecs,ham);
    for (int ecs=0; ecs<2; ++ecs)
        for (int ntsc=0; ntsc<2; ++ntsc) manual_collision_reads(ntsc,ecs);
    collision_sweep(0x1200); // lores
    collision_sweep(0x9200); // hires
    collision_sweep(0x2241); // ECS super hires
    collision_sweep(0x6a00); // HAM
    collision_sweep(0x2600); // dual playfield
    mixed_reload(0); mixed_reload(1);
    denise_timing(0);
    denise_timing(1);
    video(0);
    video(1);
    for (int combo=0; combo<8; ++combo)
        revisions(combo&1, (combo>>1)&1, combo>>2);
    programmable();
    superhires();
    puts("ECS register decode, extended blits, beam, mixed revisions and Super Hires passed");
    copper_mask();
    request_delay();
    timers();
    tod_alarm();
    clocks();
    vectors();
    blitter();
    priority(0, 0);
    priority(0, 1);
    priority(1, 0);
    constant_pcm(0); constant_pcm(1);
    serial(); modulation(); disk_roundtrip(0); disk_roundtrip(1);
    {
        a500 *m=a500_create();
        aga_t *a=m->aga;
        W(VPOSW,0);
        for (int i=0;i<2;++i) {
            aga_run_frame(a);
            CHECK(!a->lof && aga_last_frame_cck(a)==312*227);
        }
        W(VPOSW,0x8000);
        aga_run_frame(a);
        CHECK(a->lof && aga_last_frame_cck(a)==313*227);
        a500_destroy(m);
    }
    pots();
    audio();
    puts("A500 PAL/NTSC fields, memory, CIA, DMA, Copper, display, sprites, blitter and audio passed");
    return 0;
}
