/* bm_mouse.h - Pi4000: what a USB mouse's report looks like (Pi 4 / Pi 400).
 *
 * The boot protocol only promises buttons, X and Y; the wheel comes in the
 * mouse's own report format, described by its HID report descriptor. This
 * finds buttons, X, Y and the wheel in there and reads them from a report.
 * Plain C without the kernel, so tests/test_pi4_v135_mouse.c runs on a PC.
 *
 * Written from the USB HID 1.11 specification.
 * SPDX-License-Identifier: MIT
 */
#ifndef BM_MOUSE_H
#define BM_MOUSE_H
#include <stdint.h>

struct bm_mfield { uint16_t at; uint8_t bits, rel; };        /* bits 0: not there */
struct bm_mouse {
    uint8_t ok, id;                                          /* id 0: reports without an ID byte */
    uint8_t need;                                            /* bytes a report must have */
    struct bm_mfield btn[3], x, y, wheel;
};

/* 1: buttons, relative X/Y and a relative wheel found, all in one report */
static int bm_mouse_parse(struct bm_mouse *m, const uint8_t *d, uint32_t len)
{
    static const struct bm_mouse none;
    struct { uint8_t id; uint16_t bits; } pos[16];           /* how far each report ID has come */
    uint32_t npos = 0, page = 0, size = 0, count = 0, id = 0, lmin = 0;
    uint32_t use[16], nuse = 0, umin = 0, umax = 0, have_range = 0;
    int depth = 0, mouse = 0;                                /* collection depth; the mouse's own */
    *m = none;
    for (uint32_t o = 0; o < len; ) {
        uint32_t b = d[o++], n = b & 3u, v = 0;
        if (b == 0xfeu) return 0;                            /* long items: nobody uses them */
        if (n == 3u) n = 4u;
        if (n > len - o) return 0;
        for (uint32_t i = 0; i < n; i++) v |= (uint32_t)d[o + i] << (8u * i);
        o += n;
        switch (b & 0xfcu) {
        case 0x04: page = v; break;
        case 0x14: lmin = n && (v >> (8u * n - 1u)) & 1u; break;   /* only: negative or not */
        case 0x74: size = v; break;
        case 0x84: id = v & 0xffu; break;
        case 0x94: count = v; break;
        case 0xa4: case 0xb4: return 0;                      /* push / pop: leave it to the boot protocol */
        case 0x08: if (nuse < 16u) use[nuse++] = n == 4u ? v : (page << 16 | v); break;
        case 0x18: umin = n == 4u ? v : (page << 16 | v); have_range |= 1u; break;
        case 0x28: umax = n == 4u ? v : (page << 16 | v); have_range |= 2u; break;
        case 0xa0:                                           /* collection */
            depth++;
            if (!mouse && v == 1u && nuse && use[0] == 0x10002u) mouse = depth;
            nuse = have_range = 0; break;
        case 0xc0:
            if (mouse == depth) mouse = 0;
            if (depth) depth--;
            nuse = have_range = 0; break;
        case 0x80: {                                         /* input */
            uint32_t p = 0;
            while (p < npos && pos[p].id != id) p++;
            if (p == npos) {
                if (npos == 16u) return 0;
                pos[npos].id = (uint8_t)id; pos[npos++].bits = id ? 8u : 0u;
            }
            if (size > 32u || count > 256u || pos[p].bits + size * count > 512u) return 0;
            for (uint32_t i = 0; i < count; i++) {
                uint32_t at = pos[p].bits + i * size, u = 0;
                if (!mouse || (v & 3u) != 2u) break;         /* constant or array: no field of ours */
                if (nuse) u = use[i < nuse ? i : nuse - 1u];
                else if (have_range == 3u && umin + i <= umax) u = umin + i;
                struct bm_mfield *f = u >= 0x90001u && u <= 0x90003u ? &m->btn[u - 0x90001u] :
                    u == 0x10030u ? &m->x : u == 0x10031u ? &m->y : u == 0x10038u ? &m->wheel : 0;
                if (!f || f->bits || !size || size > 16u) continue;
                if (u < 0x90000u && (!(v & 4u) || !lmin)) continue;   /* X, Y, wheel: relative, signed */
                if (m->ok && m->id != id) continue;          /* all from the first report that fits */
                m->ok = 1; m->id = (uint8_t)id;
                f->at = (uint16_t)at; f->bits = (uint8_t)size;
                if ((at + size + 7u) / 8u > m->need) m->need = (uint8_t)((at + size + 7u) / 8u);
            }
            pos[p].bits = (uint16_t)(pos[p].bits + size * count);
            nuse = have_range = 0; break; }
        case 0x90: case 0xb0: nuse = have_range = 0; break;  /* output, feature */
        }
    }
    m->ok = m->ok && m->btn[0].bits && m->x.bits && m->y.bits && m->wheel.bits;
    return m->ok;
}

static int bm_mouse_field(const struct bm_mfield *f, const uint8_t *r, int sign)
{
    uint32_t v = 0;
    for (uint32_t i = 0; i < f->bits; i++)
        v |= (uint32_t)(r[(f->at + i) >> 3] >> ((f->at + i) & 7u) & 1u) << i;
    if (sign && f->bits && v >> (f->bits - 1u)) return (int)v - (int)(1u << f->bits);
    return (int)v;
}
static int bm_mouse_clip(int v) { return v > 127 ? 127 : v < -127 ? -127 : v; }

/* 1: r was a mouse report, o = buttons, X, Y, wheel (up is positive) */
static int bm_mouse_read(const struct bm_mouse *m, const uint8_t *r, uint32_t n, int o[4])
{
    if (!m->ok || n < m->need || (m->id && r[0] != m->id)) return 0;
    o[0] = 0;
    for (int i = 0; i < 3; i++) if (m->btn[i].bits && bm_mouse_field(&m->btn[i], r, 0)) o[0] |= 1 << i;
    o[1] = bm_mouse_clip(bm_mouse_field(&m->x, r, 1));
    o[2] = bm_mouse_clip(bm_mouse_field(&m->y, r, 1));
    o[3] = bm_mouse_clip(bm_mouse_field(&m->wheel, r, 1));
    return 1;
}

/* the Amiga's wheel codes (NewMouse standard): up 0x7a, down 0x7b */
static uint8_t bm_wheel_key(int wheel) { return wheel > 0 ? 0x7a : 0x7b; }

#endif
