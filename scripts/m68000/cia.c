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

void cia_flag(a500 *m, int bank, int low)
{
    cia_t *c = &m->cia[bank];
    if (low && !c->flag_low) irq(m,bank,16);
    c->flag_low = !!low;
}

void cia_index(void *ctx, int drive)
{
    if (!drive) { cia_flag(ctx,1,1); cia_flag(ctx,1,0); }
}

// The 8520 TOD is a 24-bit binary counter, not the 6526 BCD clock.
void cia_pulse(a500 *m, int bank)
{
    cia_t *c = &m->cia[bank];
    if (c->stopped) return;
    c->tod = (c->tod+1) & 0xffffff;
    // The low twelve bits can clear before the carry reaches the
    // upper half. The comparator sees that transient on increments only.
    if (c->tod == c->alarm ||
        (!(c->tod & 0xfff) && ((c->tod-1) & 0xfff000) == c->alarm))
        irq(m, bank, 4);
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

static void underflow_a(a500 *m, int bank)
{
    cia_t *c = &m->cia[bank];
    int mode = (c->r[15]>>5)&3;
    if (mode==2 || (mode==3 && c->cnt)) tick(m,bank,1);
    if (!(c->r[14]&64)) return;
    if (!c->bits) {
        if (!c->tx_pending) return;
        c->tx_pending=0;
        c->shift=c->r[12];
        c->bits=8;
    }
    c->cnt ^= 1;
    if (!c->cnt) c->sp=c->shift>>7;
    else {
        c->shift <<= 1;
        if (!--c->bits) irq(m,bank,8);
    }
}

void cia_cnt(a500 *m, int bank, int high, int sp)
{
    cia_t *c=&m->cia[bank];
    if (c->r[14]&64) return;
    int rising=high && !c->cnt;
    c->cnt=!!high;
    c->sp=!!sp;
    if (!rising) return;
    if ((c->r[14]&32) && tick(m,bank,0)) underflow_a(m,bank);
    if ((c->r[15]&96)==32) tick(m,bank,1);
    c->shift=(c->shift<<1)|c->sp;
    if (++c->bits==8) {
        c->r[12]=c->shift;
        c->bits=0;
        irq(m,bank,8);
    }
}

// A keyboard transmits the inverted key number, followed by the up bit.
int cia_key(a500 *m, uint8_t raw)
{
    cia_t *c=&m->cia[0];
    if ((c->r[14]&64) || c->bits || (c->pending&8)) return 0;
    uint8_t wire=~((raw<<1)|(raw>>7));
    for (int i=7;i>=0;--i) {
        cia_cnt(m,0,0,(wire>>i)&1);
        cia_cnt(m,0,1,(wire>>i)&1);
    }
    return 1;
}

void cia_tick(a500 *m)
{
    for (int i=0; i<2; ++i) {
        cia_t *c = &m->cia[i];
        // A register write must not interrupt the writing instruction
        // before the CIA has sampled the comparator on the next E clock.
        if (c->alarm_pending) {
            c->alarm_pending = 0;
            irq(m, i, 4);
        }
        // Paula can be acknowledged while the CIA still drives /INT low.
        // Only an ICR read releases that line.
        unsigned bit = i ? INTF_EXTER : INTF_PORTS;
        if (c->asserted && !(m->aga->intreq & bit)) aga_intreq_set(m->aga, bit);
        if (!(c->r[14]&32) && tick(m,i,0)) underflow_a(m,i);
        if (!(c->r[15]&96)) tick(m,i,1);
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
            int equal = c->tod == c->alarm;
            *dest = (*dest & ~(255u<<shift)) | ((unsigned)data<<shift);
            // Only a transition into equality produces a new event.
            // Latch it even if the counter advances before the next E clock.
            if (!equal && c->tod == c->alarm) c->alarm_pending = 1;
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
        if (r==12 && (c->r[14]&64)) c->tx_pending=1;
        if (r==14) data &= 0x7f; // 8520 CRA has no 50/60 Hz TOD selector.
        if (r==14 && ((data^c->r[14])&64)) {
            c->cnt=c->sp=1;
            c->bits=c->tx_pending=0;
        }
        if (r >= 14) {
            if (data & 16) c->timer[r-14] = c->reload[r-14];
            data &= ~16;
        }
        c->r[r] = data;
    }
    return c->r[r];
}
