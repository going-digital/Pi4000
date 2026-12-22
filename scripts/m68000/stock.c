// SPDX-License-Identifier: GPL-2.0-only
#include "stock.h"

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1]<<8 | p[2]<<16 | (uint32_t)p[3]<<24;
}

a500 *stock_open(const uint8_t *p, size_t n)
{
    if (n < 24 || n > STOCK_LIMIT || memcmp(p, "PI4K0001", 8)) return NULL;
    unsigned model=p[8], ntsc=p[9], slow=p[10], expanded=p[11];
    unsigned rom=le32(p+12), disk=le32(p+16);
    if (model>5 || ntsc>1 || slow>1 || expanded>1 ||
        (model>=4 ? slow : expanded) || (rom!=ROM && rom!=2*ROM) ||
        (disk && disk!=DD) || 24+rom+disk != n) return NULL;
    uint32_t crc=~0u;
    for (size_t i=0;i<n;++i) {
        if (i>=20 && i<24) continue;
        crc ^= p[i];
        for (int bit=0;bit<8;++bit) crc=(crc>>1)^((0u-(crc&1))&0xedb88320u);
    }
    if (~crc!=le32(p+20)) return NULL;
    unsigned chip = expanded ? 4*CHIP : (model>=4 || (model&1)) ? 2*CHIP : CHIP;
    a500 *m=a500_board(ntsc,chip,model>=2,slow,model==5);
    m->rom_size=rom;
    memcpy(m->rom,p+24,rom);
    if (disk && aga_disk_insert(m->aga,0,p+24+rom,disk,1)) {
        a500_destroy(m);
        return NULL;
    }
    return m;
}

int stock_field(a500 *m, int16_t pcm[2048])
{
    int field=aga_frame_count(m->aga);
    while (aga_frame_count(m->aga)==field)
        if (cpu00_step(m->cpu)<=0 || cpu00_halted(m->cpu)) return -1;
    return aga_audio_pull(m->aga,pcm,1024,48000);
}

void stock_measure(struct stock_stats *s, uint64_t ticks, uint64_t hz, aga_t *a)
{
    s->total+=ticks;
    if (ticks>s->worst) s->worst=ticks;
    uint64_t rate = a->ntsc_strap ? 3579545 : 3546895;
    if (ticks > hz*aga_last_frame_cck(a)/rate) ++s->late;
}
