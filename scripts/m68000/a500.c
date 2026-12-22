// SPDX-License-Identifier: GPL-2.0-only
#include "a500.h"
#include <inttypes.h>
#include <stdlib.h>

extern int aga_disk_ndrives, aga_disk_turbo;

static int cia_address(unsigned a)
{
    return (a >> 12) == 0xbfd || (a >> 12) == 0xbfe;
}

static uint8_t advance(void *ctx, int64_t clock)
{
    a500 *m = ctx;
    aga_t *a = m->aga;
    while (m->cck < (uint64_t)clock/2) {
        int record = m->trace && aga_frame_count(a) == m->trace_frame;
        int h = a->hpos, v = a->vpos, ipl = a->ipl;
        aga_run_cycles(a, 1);
        ++m->cck;
        ++m->slots[a->grant.type];
        if (!a->hpos) {
            cia_pulse(m, 1);
            if (!a->vpos) cia_pulse(m, 0);
        }
        if (!(m->cck % 5)) cia_tick(m);
        if (record && a->grant.type)
            fprintf(m->trace, "%llu,%d,%d,D%u,%06x,%04x,,,%d\n",
                    m->cck*2,v,h,a->grant.type,a->grant.addr,a->grant.reg,a->ipl);
        if (record && ipl != a->ipl)
            fprintf(m->trace, "%llu,%d,%d,IPL,,,,,%d\n",m->cck*2,v,h,a->ipl);
    }
    return aga_get_ipl(a);
}

static uint16_t arbitrate(void *ctx, const cycle00 *e)
{
    a500 *m = ctx;
    aga_t *a = m->aga;
    unsigned addr = e->address;
    if (cia_address(addr)) {
        unsigned wait = (10 - e->clock % 10) % 10;
        m->cia_waits += wait;
        return wait;
    }
    if ((addr >= 0x200000 || m->overlay) && (addr >> 12) != 0xdff &&
        !(m->slow && addr >= 0xc00000 && addr < 0xc80000)) return 0;
    if (a->grant.type != AGA_DMA_FREE) {
        if (a->grant.type == AGA_DMA_BLITTER) ++a->denied;
        ++m->waits;
        return 2;
    }
    a->denied = 0;
    --m->slots[AGA_DMA_FREE];
    ++m->slots[AGA_DMA_CPU];
    return 0;
}

int a500_access(void *ctx, cycle00 *e)
{
    a500 *m = ctx;
    unsigned a = e->address;
    int word = e->lanes == 3, write = e->kind == CPU00_WRITE;
    if (e->kind == CPU00_ACK) {
        ++m->interrupts[e->data];
        if (m->trace && aga_frame_count(m->aga) == m->trace_frame)
            fprintf(m->trace, "%" PRId64 ",%d,%d,ACK,%06x,%04x,%u,%u,%u\n",
                    e->clock,m->aga->vpos,m->aga->hpos,e->address,e->data,e->lanes,e->fc,e->ipl);
        return 0;
    }
    int ipl = m->aga->ipl;
    uint16_t v = e->data;
    if (!write) v = word ? 0xffff : 0xff;
    int low = a < 0x200000;
    int rom = a >= 0xf80000 || (low && m->overlay);
    if (rom || low || (m->slow && a >= 0xc00000 && a < 0xc80000)) {
        uint8_t *ram = rom ? m->rom : low ? m->chip : m->slow;
        unsigned offset = a & (rom ? ROM-1 : low ? m->aga->chipmask : CHIP-1);
        if (write) {
            if (!rom) {
                if (word) ram[offset++] = v>>8;
                ram[offset] = v;
                m->aga->bus_word = word ? v : v * 0x101;
            }
        } else {
            // Chip and slow RAM drive both lanes, even for a byte read.
            uint16_t data = (ram[offset & ~1u]<<8) | ram[offset | 1];
            if (!rom) m->aga->bus_word = data;
            v = word ? data : ram[offset];
        }
    } else if (cia_address(a)) {
        unsigned bank = (a>>12)&1;
        if (word || ((a&1) != bank)) {
            uint8_t byte = cia_access(m, bank, (a>>8)&15, write, bank && word ? v>>8 : v);
            if (!write) v = !word ? byte : bank ? (byte<<8)|255 : 0xff00|byte;
        }
    } else if ((a>>12) == 0xdff) {
        if (write) {
            m->aga->bus_word = word ? v : v * 0x101;
            aga_write(m->aga, a, v, 1+word);
        } else {
            uint16_t data = aga_read(m->aga, a & ~1u, 2);
            m->aga->bus_word = data;
            v = word ? data : (a & 1) ? data & 255 : data >> 8;
        }
    }
    e->data = v;
    if (m->trace && aga_frame_count(m->aga) == m->trace_frame) {
        fprintf(m->trace, "%" PRId64 ",%d,%d,%c,%06x,%04x,%u,%u,%u\n",
                e->clock,m->aga->vpos,m->aga->hpos,write?'W':'R',e->address,v,e->lanes,e->fc,e->ipl);
        if (ipl != m->aga->ipl)
            fprintf(m->trace, "%" PRId64 ",%d,%d,IPL,,,,,%d\n",
                    e->clock,m->aga->vpos,m->aga->hpos,m->aga->ipl);
    }
    return 0;
}

a500 *a500_create(void)
{
    return a500_model(0, 0, 0);
}

a500 *a500_model(int ntsc, int enhanced, int slow)
{
    a500 *m = calloc(1, sizeof *m);
    if (!m) exit(2);
    aga_disk_ndrives = aga_disk_turbo = 1;
    m->overlay = 1;
    if (slow && !(m->slow = calloc(1, CHIP))) exit(2);
    m->aga = aga_create(m->chip, enhanced ? 2*CHIP : CHIP,
                        &(aga_config_t){.render=1, .collisions=1, .ntsc=ntsc, .weave=1});
    if (!m->aga) exit(2);
    aga_set_hooks(m->aga, &(aga_hooks_t){.user=m, .disk_index=cia_index});
    aga_set_ecs_forced(m->aga, 1);
    m->cpu = cpu00_create((bus00){m,advance,arbitrate,a500_access,1});
    if (!m->cpu) exit(2);
    return m;
}

void a500_destroy(a500 *m)
{
    cpu00_destroy(m->cpu);
    aga_destroy(m->aga);
    free(m->slow);
    free(m);
}

static void load(const char *name, uint8_t *bytes, size_t size)
{
    FILE *in = fopen(name, "rb");
    if (!in || fread(bytes,1,size,in)!=size || fgetc(in)!=EOF || ferror(in)) {
        fprintf(stderr, "Need a %zu byte image: %s\n", size, name);
        exit(2);
    }
    fclose(in);
}

static void picture(a500 *m, const char *path)
{
    FILE *out = fopen(path,"wbx");
    if (!out) { perror(path); exit(2); }
    const uint32_t *fb = aga_framebuffer(m->aga);
    // Use the completed field, even across a BEAMCON0 change at VBlank.
    unsigned height = m->aga->completed_ntsc ?
        AGA_NTSC_VPOS - AGA_VBLANK_END_NTSC : AGA_OUT_H;
    fprintf(out,"P6\n%d %d\n255\n", AGA_OUT_W, height*2);
    for (unsigned y=0; y<height*2; ++y)
        for (unsigned x=0; x<AGA_OUT_W; ++x)
            for (int s=16; s>=0; s-=8) fputc(fb[(m->aga->weave_done ? y : y/2)*AGA_OUT_W+x]>>s,out);
    if (ferror(out) || fclose(out)) exit(2);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1],"--test")) return a500_tests();
    int slow = 0, enhanced = 0, ntsc = 0;
    while (argc > 1 && argv[1][0] == '-') {
        if (!strcmp(argv[1],"--slow")) slow = 1;
        else if (!strcmp(argv[1],"--ntsc")) ntsc = 1;
        else if (!strcmp(argv[1],"--8372a")) enhanced = 1;
        else return 2;
        --argc;
        ++argv;
    }
    if (argc<4 || argc>5) {
        fprintf(stderr, "a500 [--ntsc] [--8372a] [--slow] kick13.rom new.ppm frames [df0.adf]\n");
        return 2;
    }
    a500 *m = a500_model(ntsc, enhanced, slow);
    fprintf(stderr,"agnus=%s strap=%s chip=%u slow=%u denise=8362\n",
            enhanced ? "8372A" : ntsc ? "8370" : "8371", ntsc ? "NTSC" : "PAL",
            m->aga->chipmask+1, slow ? CHIP : 0);
    load(argv[1], m->rom, ROM);
    if (argc==5) {
        uint8_t *disk = malloc(DD);
        if (!disk) return 2;
        load(argv[4], disk, DD);
        if (aga_disk_insert(m->aga,0,disk,DD,1)) return 2;
        free(disk);
    }
    char *end;
    long frames = strtol(argv[3], &end, 10);
    if (*end || frames<1 || frames>50000) return 2;
    if (getenv("A500_TRACE")) {
        if (getenv("A500_TRACE_FRAME")) {
            long frame = strtol(getenv("A500_TRACE_FRAME"), &end, 10);
            if (*end || frame<1 || frame>frames) return 2;
            m->trace_frame = (int)frame-1;
        }
        m->trace = fopen(getenv("A500_TRACE"),"wx");
        if (!m->trace) return 2;
        fputs("clock,vpos,hpos,op,address,data,lanes,fc,ipl\n",m->trace);
    }
    if (cpu00_reset(m->cpu)) return 1;
    aga_t *a = m->aga;
    uint64_t samples = 0;
    int audible = 0, last_audio = 0;
    for (int frame=1; frame<=frames; frame++) {
        while (aga_frame_count(a)<frame) if (cpu00_step(m->cpu)<=0) return 1;
        int16_t pcm[2048];
        int n = aga_audio_pull(a, pcm, 1024, 48000);
        samples += n;
        for (int i=0; i<2*n; ++i) {
            if (pcm[i]) { ++audible; last_audio = frame; break; }
        }
        state00 s;
        cpu00_get(m->cpu,&s);
        if (frame == frames || frame%100==0)
            fprintf(stderr,"frame=%d pc=%06x sr=%04x sp=%06x ovl=%u dma=%04x irq=%04x ena=%04x ack=%llu blits=%u\n",
                frame,s.pc,s.sr,s.ssp,m->overlay,a->dmacon,a->intreq,a->intena,m->interrupts[3],a->blit_count);
    }
    fprintf(stderr,"samples=%llu audible_frames=%d last_audio=%d\n", samples,audible,last_audio);
    fprintf(stderr,"irq1=%llu irq2=%llu irq3=%llu irq4=%llu irq5=%llu irq6=%llu\n",
            m->interrupts[1],m->interrupts[2],m->interrupts[3],m->interrupts[4],m->interrupts[5],m->interrupts[6]);
    fprintf(stderr,"cck=%llu waits=%llu cia=%llu slots",m->cck,m->waits,m->cia_waits);
    for (int i=0;i<=8;++i) fprintf(stderr," %llu",m->slots[i]);
    fprintf(stderr,"\n");
    picture(m,argv[2]);
    if (m->trace && (ferror(m->trace) || fclose(m->trace))) return 2;
    a500_destroy(m);
}
