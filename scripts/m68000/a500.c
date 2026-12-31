// SPDX-License-Identifier: GPL-2.0-only
#include "a500.h"
#include "stock.h"
#include <inttypes.h>
#include <stdlib.h>

extern int aga_disk_ndrives, aga_disk_turbo;

static int cia_address(unsigned a)
{
    return (a >> 12) >= 0xbfc && (a >> 12) <= 0xbfe;
}

// INTREQ writes become visible in the register before they reach the
// CPU pins. Keep independent deadlines for back-to-back rising levels.
// Four colour clocks is the shortest delay matching probe1..4 here.
static void sample_ipl(a500 *m, int old, int delay)
{
    int level = m->aga->ipl;
    if (level >= m->pins) m->mask_due = 0;
    if (level != old) {
        if (level > old) m->ipl_due[level] = delay ? m->cck + delay : 0;
        if (level < old)
            for (int i=level+1; i<=old; ++i) m->ipl_due[i] = 0;
    }
    // An acknowledged lower request may disappear while a higher one
    // is waiting to reach the pins. Never replay a cancelled request.
    static const uint16_t sources[7] = {0,7,8,0x70,0x780,0x1800,0x2000};
    unsigned active = m->aga->intreq & m->aga->intena;
    for (int i=1;i<level;++i)
        if (!(active & sources[i])) m->ipl_due[i]=0;
    if (level == m->pins && level == old) return;
    if (m->ipl_due[level] > m->cck) {
        // A previous pending lower level can become visible first.
        while (level > m->pins && (!m->ipl_due[level] || m->ipl_due[level] > m->cck))
            --level;
    }
    if (level == m->pins || m->cck < m->mask_due) return;
    m->pins = level;
    if (m->trace && (m->trace_frame < 0 || aga_frame_count(m->aga)==m->trace_frame))
        fprintf(m->trace, "%llu,%d,%d,IPL,,,,,%d\n",m->cck*2,m->aga->vpos,m->aga->hpos,level);
}

static uint8_t advance(void *ctx, int64_t clock)
{
    a500 *m = ctx;
    aga_t *a = m->aga;
    while (m->cck < (uint64_t)clock/2) {
        int record = m->trace && aga_frame_count(a) == m->trace_frame;
        int h = a->hpos, v = a->vpos, ipl = a->ipl;
        m->slot_h = h;
        m->slot_v = v;
        m->trace_slot = record;
        int vertb_edge = !(a->intreq & INTF_VERTB);
        int copper_irq = a->blt.copper_irq_pipe & 1;
        int blit_irq = (a->blt.irq_pipe & 1) && !(a->intreq & INTF_BLIT);
        aga_run_cycles(a, 1);
        if (h == 227 && !a->hpos) ++m->long_lines;
        ++m->cck;
        ++m->slots[a->grant.type];
        if (a->hpos == a->timing.hs &&
            (!(a->timing.control & BEAMCON0_VARHSYEN) || a->timing.hs != a->timing.he))
            cia_pulse(m, 1);
        if (!a->hpos && a->vpos == a->timing.vs &&
            (!(a->timing.control & BEAMCON0_VARVSYEN) || a->timing.vs != a->timing.ve))
            cia_pulse(m, 0);
        if (!(m->cck % 5)) cia_tick(m);
        // Copper masking changes INTENAR immediately, but the CPU can
        // still sample the outgoing priority during propagation. Preserve
        // only a level already on the pins, never a cancelled request.
        if (a->grant.type == AGA_DMA_COPPER && a->grant.reg == INTENA &&
            a->ipl < m->pins && ipl == m->pins)
            m->mask_due = m->cck + 4;
        // Only a new hardware blank that raises IPL starts the VERTB
        // response. A masked request or later software write does not.
        vertb_edge = vertb_edge && (a->intreq & a->intena & INTF_VERTB) &&
                     !a->vpos && !a->hpos && ipl < 3 && a->ipl == 3;
        if (vertb_edge)
            m->vertb_ack_due = m->cck + 21;
        if (m->vertb_ack_due && !(a->intreq & a->intena & INTF_VERTB))
            m->vertb_ack_due = 0;
        if (ipl != a->ipl || m->pins != ipl)
            sample_ipl(m,ipl,
                vertb_edge ? 6 :
                blit_irq && a->ipl == 3 && (a->intena & INTF_BLIT) ?
                    (copper_irq ? 3 : 4) :
                (a->grant.type == AGA_DMA_COPPER && a->grant.reg == INTREQ ? 4 : 0));
        if (record && a->grant.type)
            fprintf(m->trace, "%llu,%d,%d,D%u,%06x,%04x,,,%d\n",
                    m->cck*2,v,h,a->grant.type,a->grant.addr,a->grant.reg,m->pins);
    }
    return m->pins;
}

static uint16_t arbitrate(void *ctx, const cycle00 *e)
{
    a500 *m = ctx;
    aga_t *a = m->aga;
    if (e->kind == CPU00_ACK) {
        // CPU space, never Chip RAM. Bound the earliest standalone
        // VERTB response. A later instruction boundary can already have
        // absorbed this delay. The two limits are empirical (vhpos2,
        // vblank6), not an E-clock model for all autovectors.
        if (e->data == 3 && m->vertb_ack_due > m->cck &&
            (a->intreq & a->intena & (INTF_VERTB | INTF_BLIT | INTF_COPER)) == INTF_VERTB)
            return 2*(m->vertb_ack_due-m->cck);
        return 0;
    }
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
        ++m->blocked[a->grant.type];
        if (m->trace_slot)
            fprintf(m->trace,"%llu,%d,%d,WAIT,%06x,%04x,%u,%u,%u\n",
                    m->cck*2,m->slot_v,m->slot_h,addr,a->grant.type,e->lanes,e->fc,e->ipl);
        ++m->waits;
        return 2;
    }
    a->denied = 0;
    a->grant = (aga_slot_t){AGA_DMA_CPU,0,addr};
    if (m->trace_slot)
        fprintf(m->trace,"%llu,%d,%d,D2,%06x,0000,%u,%u,%u\n",
                m->cck*2,m->slot_v,m->slot_h,addr,e->lanes,e->fc,e->ipl);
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
        if (m->trace && (m->trace_frame < 0 || aga_frame_count(m->aga) == m->trace_frame))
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
        unsigned offset = a & (rom ? m->rom_size-1 : low ? m->aga->chipmask : CHIP-1);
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
        // Active-low selects A12 and A13. BFCxxx selects both lanes.
        for (unsigned bank=0;bank<2;++bank) {
            if ((a & (0x1000u<<bank)) || (!word && (a&1)==bank)) continue;
            unsigned shift=word && bank ? 8 : 0;
            uint8_t byte=cia_access(m,bank,(a>>8)&15,write,v>>shift);
            if (!write) v=(v & ~(255u<<shift)) | (byte<<shift);
        }
    } else if ((a>>12) == 0xdff) {
        if (write) {
            m->aga->bus_word = word ? v : v * 0x101;
            aga_write(m->aga, a, v, 1+word);
            if (ipl != m->aga->ipl || m->pins != ipl)
                sample_ipl(m,ipl,(a & 0x1fe) == INTREQ ? 4 : 0);
        } else {
            uint16_t data = aga_read(m->aga, a & ~1u, 2);
            m->aga->bus_word = data;
            v = word ? data : (a & 1) ? data & 255 : data >> 8;
        }
    }
    e->data = v;
    if (m->trace && (m->trace_frame < 0 ?
        ((a >= 0x7fef0 && a < 0x7ff00 && write) || (a < 0x100 && !write) ||
         a == 0xdff09a || a == 0xdff09c || a == 0xdff006 || a == 0xdff004) :
        aga_frame_count(m->aga) == m->trace_frame)) {
        fprintf(m->trace, "%" PRId64 ",%d,%d,%c,%06x,%04x,%u,%u,%u\n",
                e->clock,m->aga->vpos,m->aga->hpos,write?'W':'R',e->address,v,e->lanes,e->fc,e->ipl);
    }
    return 0;
}

a500 *a500_create(void)
{
    return a500_model(0, 0, 0);
}

a500 *a500_model(int ntsc, int enhanced, int slow)
{
    return a500_board(ntsc, enhanced ? 2*CHIP : CHIP, 0, slow, 0);
}

a500 *a500_board(int ntsc, unsigned chip_size, int denise, int slow, int a600)
{
    a500 *m = calloc(1, sizeof *m);
    if (!m) exit(2);
    aga_disk_ndrives = aga_disk_turbo = 1;
    m->overlay = 1;
    m->rom_size = ROM;
    m->a600 = a600;
    for (int i=0;i<2;++i) m->cia[i].cnt=m->cia[i].sp=1;
    if (slow && !(m->slow = calloc(1, CHIP))) exit(2);
    m->aga = aga_create(m->chip, chip_size,
                        &(aga_config_t){.render=1, .collisions=1, .ntsc=ntsc, .weave=1, .denise_8373=denise});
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

#ifndef STOCK_CM5
#include <time.h>
static uint64_t elapsed_ns(clockid_t id)
{
    struct timespec now;
    clock_gettime(id, &now);
    return (uint64_t)now.tv_sec*1000000000 + now.tv_nsec;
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
    unsigned height = m->aga->completed_height;
    fprintf(out,"P6\n%d %d\n255\n", AGA_OUT_W, height*2);
    for (unsigned y=0; y<height*2; ++y)
        for (unsigned x=0; x<AGA_OUT_W; ++x)
            for (int s=16; s>=0; s-=8) fputc(fb[(m->aga->weave_done ? y : y/2)*AGA_OUT_W+x]>>s,out);
    if (ferror(out) || fclose(out)) exit(2);
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1],"--test")) return a500_tests();
    a500 *m = NULL;
    const char *save = NULL;
    int agnus_8375 = 0;
    if (argc == 5 && !strcmp(argv[1],"--stock")) {
        FILE *media = fopen(argv[2],"rb");
        if (!media) return 2;
        uint8_t *buf = malloc(STOCK_LIMIT+1);
        if (!buf) return 2;
        size_t len = fread(buf,1,STOCK_LIMIT+1,media);
        if (!ferror(media)) m = stock_open(buf,len);
        fclose(media);
        if (m) agnus_8375 = buf[8]>=4;
        free(buf);
        if (!m) return 2;
        ++argv;
        argc = 4;
    } else {
        int slow = 0, enhanced = 0, ntsc = 0, denise = 0;
        int plus = 0, a600 = 0, expanded = 0;
        while (argc > 1 && argv[1][0] == '-') {
            if (!strcmp(argv[1],"--slow")) slow = 1;
            else if (!strcmp(argv[1],"--save-adf") && argc>2 && !save) {
                save=argv[2]; ++argv; --argc;
            }
            else if (!strcmp(argv[1],"--ntsc")) ntsc = 1;
            else if (!strcmp(argv[1],"--8372a")) enhanced = 1;
            else if (!strcmp(argv[1],"--8373")) denise = 1;
            else if (!strcmp(argv[1],"--a500plus")) plus = 1;
            else if (!strcmp(argv[1],"--a600")) a600 = 1;
            else if (!strcmp(argv[1],"--2m")) expanded = 1;
            else return 2;
            --argc;
            ++argv;
        }
        if ((save && argc!=5) || argc<4 || argc>5 || plus+a600>1 || (expanded && !(plus || a600)) ||
            ((plus || a600) && (slow || enhanced || denise))) {
            fprintf(stderr, "a500 [--save-adf new.adf] [--ntsc] [[--8372a] [--8373] [--slow] | (--a500plus|--a600) [--2m]] kick.rom new.ppm frames [df0.adf]\n");
            return 2;
        }
        if (plus || a600) denise = agnus_8375 = 1;
        unsigned size = expanded ? 4*CHIP : (plus || a600 || enhanced) ? 2*CHIP : CHIP;
        m = a500_board(ntsc, size, denise, slow, a600);
        FILE *rom = fopen(argv[1], "rb");
        if (!rom) { perror(argv[1]); return 2; }
        m->rom_size = fread(m->rom, 1, sizeof m->rom, rom);
        if ((m->rom_size != ROM && m->rom_size != 2*ROM) || fgetc(rom)!=EOF || ferror(rom)) {
            fprintf(stderr, "Expected a 256 or 512 KiB Kickstart ROM\n");
            return 2;
        }
        fclose(rom);
        if (argc==5) {
            uint8_t *disk = malloc(DD);
            if (!disk) return 2;
            load(argv[4], disk, DD);
            if (aga_disk_insert(m->aga,0,disk,DD,!save)) return 2;
            free(disk);
        }
    }
    fprintf(stderr,"agnus=%s strap=%s chip=%u slow=%u denise=%s\n",
            agnus_8375 ? "8375" : ecs_agnus(m->aga) ? "8372A" : m->aga->ntsc ? "8370" : "8371",
            m->aga->ntsc ? "NTSC" : "PAL", m->aga->chipmask+1, m->slow ? CHIP : 0,
            m->aga->cfg.denise_8373 ? "8373" : "8362");
    char *end;
    long frames = strtol(argv[3], &end, 10);
    if (*end || frames<1 || frames>50000) return 2;
    if (getenv("A500_TRACE")) {
        if (getenv("A500_TRACE_EXCEPTIONS")) m->trace_frame = -1;
        else if (getenv("A500_TRACE_FRAME")) {
            long frame = strtol(getenv("A500_TRACE_FRAME"), &end, 10);
            if (*end || frame<1 || frame>frames) return 2;
            m->trace_frame = (int)frame-1;
        }
        m->trace = fopen(getenv("A500_TRACE"),"wx");
        if (!m->trace) return 2;
        fputs("clock,vpos,hpos,op,address,data,lanes,fc,ipl\n",m->trace);
    }
    const char *pcm_path=getenv("A500_PCM");
    FILE *audio=pcm_path ? fopen(pcm_path,"wbx") : NULL;
    if (pcm_path && !audio) { perror(pcm_path); return 2; }
    if (cpu00_reset(m->cpu)) return 1;
    aga_t *a = m->aga;
    uint64_t samples = 0;
    int audible = 0, last_audio = 0;
    struct stock_stats stats = {0}, cpu = {0};
    for (int frame=1; frame<=frames; frame++) {
        uint64_t start = elapsed_ns(CLOCK_MONOTONIC);
        uint64_t work = elapsed_ns(CLOCK_THREAD_CPUTIME_ID);
        int16_t pcm[2048];
        int n = stock_field(m,pcm);
        if (n < 0) return 1;
        if (audio && fwrite(pcm,sizeof *pcm,2*n,audio)!=(size_t)(2*n)) return 2;
        stock_measure(&cpu, elapsed_ns(CLOCK_THREAD_CPUTIME_ID)-work, 1000000000, a);
        stock_measure(&stats, elapsed_ns(CLOCK_MONOTONIC)-start, 1000000000, a);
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
    fprintf(stderr,"wall_ns=%llu worst_wall_ns=%llu late_fields=%u "
                   "cpu_ns=%llu worst_cpu_ns=%llu cpu_overruns=%u\n",
            stats.total, stats.worst, stats.late, cpu.total, cpu.worst, cpu.late);
    fprintf(stderr,"samples=%llu audible_frames=%d last_audio=%d\n", samples,audible,last_audio);
    fprintf(stderr,"irq1=%llu irq2=%llu irq3=%llu irq4=%llu irq5=%llu irq6=%llu\n",
            m->interrupts[1],m->interrupts[2],m->interrupts[3],m->interrupts[4],m->interrupts[5],m->interrupts[6]);
    fprintf(stderr,"long_lines=%llu lol_resets=%u conflicts=%u ",m->long_lines,a->lol_resets,a->slot_conflicts);
    for (int i=1;i<=8;++i) fprintf(stderr,"wait%d=%llu ",i,m->blocked[i]);
    if (a->slot_conflicts) return 1;
    fprintf(stderr,"cck=%llu waits=%llu cia=%llu slots",m->cck,m->waits,m->cia_waits);
    for (int i=0;i<=8;++i) fprintf(stderr," %llu",m->slots[i]);
    fprintf(stderr,"\n");
    if (audio && fclose(audio)) return 2;
    if (save) {
        uint32_t size=0;
        const uint8_t *image=aga_disk_image(a,0,&size,NULL);
        if (!image || size!=DD || a->dsk->dma_active) return 2;
        FILE *out=fopen(save,"wbx");
        if (!out) { perror(save); return 2; }
        size_t written=fwrite(image,1,size,out);
        if (fclose(out) || written!=size) return 2;
    }
    picture(m,argv[2]);
    if (m->trace && (ferror(m->trace) || fclose(m->trace))) return 2;
    a500_destroy(m);
}
#endif
