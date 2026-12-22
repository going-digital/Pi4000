// SPDX-License-Identifier: GPL-2.0-only
#include "a500.h"

static void irq(a500 *m, int bank, unsigned bits)
{
    cia_t *c = &m->cia[bank];
    c->pending |= bits;
    if (!c->asserted && (c->pending & c->mask)) {
        c->asserted = 1;
        aga_intreq_set(m->aga, bank ? INTF_EXTER : INTF_PORTS);
    }
}

void cia_index(void *ctx, int drive)
{
    if (!drive) irq(ctx, 1, 16);
}

// The 8520 TOD is a 24-bit binary counter, not the 6526 BCD clock.
void cia_pulse(a500 *m, int bank)
{
    cia_t *c = &m->cia[bank];
    if (c->stopped) return;
    c->tod = (c->tod+1) & 0xffffff;
    if (c->tod == c->alarm) irq(m, bank, 4);
}

static int tick(a500 *m, int bank, int t)
{
    cia_t *c = &m->cia[bank];
    uint8_t *ctrl = &c->r[14+t];
    if (!(*ctrl & 1) || c->timer[t]--) return 0;
    c->timer[t] = c->reload[t];
    if (*ctrl & 8) *ctrl &= ~1;
    irq(m, bank, 1u<<t);
    return 1;
}

void cia_tick(a500 *m)
{
    for (int i=0; i<2; ++i) {
        cia_t *c = &m->cia[i];
        // Paula can be acknowledged while the CIA still drives /INT low.
        // Only an ICR read releases that line.
        unsigned bit = i ? INTF_EXTER : INTF_PORTS;
        if (c->asserted && !(m->aga->intreq & bit)) aga_intreq_set(m->aga, bit);
        int underflow = !(c->r[14] & 32) && tick(m, i, 0);
        int mode = (c->r[15] >> 5) & 3;
        if (!mode || (mode >= 2 && underflow)) tick(m, i, 1);
    }
}

uint8_t cia_access(a500 *m, unsigned bank, unsigned r, int write, uint8_t data)
{
    cia_t *c = &m->cia[bank];
    if (m->a600 && !bank && write) m->overlay = 0;
    if (r < 4) {
        unsigned port = r & 1;
        if (write) c->r[r] = data;
        uint8_t ddr = c->r[2+port];
        uint8_t pins = c->r[port] | ~ddr;
        if (!bank && !port) {
            if (!m->a600) m->overlay = pins & 1;
            uint8_t drive;
            if (!write && aga_disk_cia_pra(m->aga, &drive))
                pins &= drive | 0xc3;
        }
        if (write && bank && port) aga_disk_cia_prb(m->aga, pins);
        return r < 2 ? pins : ddr;
    }
    if (r <= 7) {
        unsigned t = (r-4)/2, shift = 8*(r&1);
        if (write) {
            c->reload[t] = (c->reload[t] & ~(255u<<shift)) | ((unsigned)data<<shift);
            if (shift) {
                if (!(c->r[14+t] & 1)) c->timer[t] = c->reload[t];
                if (c->r[14+t] & 8) c->r[14+t] |= 1;
            }
        }
        return c->timer[t] >> shift;
    }
    if (r <= 10) {
        unsigned shift = 8*(r-8);
        if (write) {
            uint32_t *dest = (c->r[15]&128) ? &c->alarm : &c->tod;
            *dest = (*dest & ~(255u<<shift)) | ((unsigned)data<<shift);
            if (dest == &c->tod && r != 9) c->stopped = r == 10;
            return 0;
        }
        if (r == 10 && !c->latched) {
            c->snapshot = c->tod;
            c->latched = 1;
        }
        uint32_t value = c->latched ? c->snapshot : c->tod;
        if (r == 8) c->latched = 0;
        return value >> shift;
    }
    if (r == 13) {
        if (write) {
            if (data & 128) c->mask |= data & 31;
            else c->mask &= ~data;
            irq(m, bank, 0);
            return 0;
        }
        uint8_t value = c->pending | (c->asserted ? 128 : 0);
        c->pending = c->asserted = 0;
        return value;
    }
    if (write) {
        if (r >= 14) {
            if (data & 16) c->timer[r-14] = c->reload[r-14];
            data &= ~16;
        }
        c->r[r] = data;
    }
    return c->r[r];
}
