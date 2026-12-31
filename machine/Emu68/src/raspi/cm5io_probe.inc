/* Diagnostic only. Read-only storage and CDC smoke test.
 * Included by start_rpi64.c so the probe uses the normal Emu68 boot font. */
extern uint32_t frf_get_board_revision(void);
extern uint32_t *FBReq;
static uint16_t *probe_screen;
static uint32_t probe_stride;
static uint64_t probe_hz;

static void probe_line(unsigned row, const char *s, uint16_t colour)
{
    kprintf("[CM5IO] %s\n", s);
    if (!probe_screen || row >= 17) return;
    uint16_t *line = probe_screen + (42 + row * 36) * probe_stride + 48;
    for (unsigned i = 0; i < 72 && s[i]; ++i) {
        unsigned ch = (unsigned char)s[i];
        if (ch < 32 || ch > 126) ch = '?';
        const uint8_t *glyph = topaz8_chardata + (topaz8_charloc[ch - 32] >> 19);
        for (unsigned y = 0; y < 24; ++y) {
            unsigned bits = glyph[(y / 3) * modulo];
            for (unsigned x = 0; x < 16; ++x)
                line[y * probe_stride + i * 16 + x] =
                    LE16(bits & (128u >> (x/2)) ? colour : 0x0885);
        }
    }
    asm volatile("dsb sy" ::: "memory");
}

static void probe_hex(unsigned row, const char *label, uint32_t v)
{
    char buf[72];
    unsigned n = 0;
    while (*label && n < 60) buf[n++] = *label++;
    for (int j = 28; j >= 0; j -= 4)
        buf[n++] = "0123456789ABCDEF"[(v >> j) & 15];
    buf[n] = 0;
    probe_line(row, buf, 0xffff);
}

void cm5io_probe_begin(void)
{
    void *phys = NULL;
    uint32_t stride = 0;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(probe_hz));
    kprintf("[CM5IO] S0 requesting firmware framebuffer\n");
    init_display((struct Size){1280,720}, &phys, &stride);
    /* The first GiB has a permanent uncached EL1 alias on BCM2712.
       Do not rely on the low identity map surviving mmu_init(). */
    if (LE32(FBReq[1]) == 0x80000000u && LE32(FBReq[14]) != 0 &&
        LE32(FBReq[15]) == 16 && LE32(FBReq[10]) >= 1280 &&
        LE32(FBReq[11]) >= 720 && stride >= 2560 && stride <= 16384 &&
        !(stride & 1u) && (uintptr_t)phys >= 0x10000000u &&
        (uintptr_t)phys + stride * 720u <= 0x40000000u &&
        LE32(FBReq[20]) >= stride * 720u) {
        probe_screen = (uint16_t *)(0xffffffb000000000ULL + (uintptr_t)phys);
        probe_stride = stride / 2;
        for (unsigned y = 0; y < 720; ++y)
            for (unsigned x = 0; x < 1280; ++x)
                probe_screen[y*probe_stride+x] = LE16(0x0885);
    } else {
        kprintf("[CM5IO] HDMI buffer rejected base=%p pitch=%u\n",phys,stride);
    }
    probe_line(0,"THEA1200PLUS    /    PI4000    /    CM5 IO     02",0xffe0);
    probe_line(2,"S1   Emu68 entry + early memory map",0xffff);
    probe_hex(3,"     Counter frequency (Hz)   0x",(uint32_t)probe_hz);
    probe_hex(4,"     Board revision           0x",frf_get_board_revision());
    probe_line(6,"S2   Parsing device tree ...",0xffff);
}

void cm5io_probe_tree(void)
{
    of_property_t *model = dt_find_property(dt_find_node("/"),"model");
    if (model && model->op_value && model->op_length &&
        !((char *)model->op_value)[model->op_length-1])
        probe_line(7,model->op_value,0xffff);
    of_node_t *mem = dt_find_node("/memory");
    of_property_t *reg = mem ? dt_find_property(mem,"reg") : NULL;
    if (reg && reg->op_value && reg->op_length && !(reg->op_length % 16)) {
        uint32_t *p = reg->op_value;
        uint64_t bytes = 0;
        for (unsigned i = 0; i < (unsigned)reg->op_length / 4; i += 4)
            bytes += ((uint64_t)BE32(p[i+2]) << 32) | BE32(p[i+3]);
        probe_hex(8,"     Firmware memory (MiB)    0x",(uint32_t)(bytes >> 20));
    } else probe_line(8,"     Memory ranges unavailable",0xffe0);
    probe_line(10,"S3   Preparing kernel MMU and peripheral map ...",0xffff);
}

void cm5_screen(unsigned row,const char *s,uint32_t v)
{
    probe_hex(row,s,v);
}
