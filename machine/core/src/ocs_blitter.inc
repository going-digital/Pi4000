/* SPDX-License-Identifier: GPL-2.0-only
 * One phase per colour clock. Empty phases do not claim Chip RAM.
 * Keep data in the channel registers between source and destination slots. */
enum { IDLE, SRC_A, SRC_B, SRC_C, DEST };

static void ocs_start(blitter_t *b, unsigned width, unsigned height)
{
    b->startup = 2;
    b->width = width;
    b->rows = height;
    b->pending = b->dot = b->phase = b->phases = b->x = 0;
    b->zero = b->irq_cck = 1;
    b->carry = !!(b->con1 & BLTCON1_FCI);
    b->line_mode = !!(b->con1 & BLTCON1_LINE);
    unsigned ch = (b->con0 >> 8) & 15;
    if (b->line_mode) {
        // Optional texture DMA precedes C. The next pattern is BMOD
        // bytes away, independent of the line direction bits.
        b->order[b->phases++] = (ch & 4) ? SRC_B : IDLE;
        b->order[b->phases++] = (ch & 2) ? SRC_C : IDLE;
        b->order[b->phases++] = IDLE;
        b->order[b->phases++] = DEST;
        return;
    }
    // A disabled A leaves a leading idle. B and C are optional.
    // D can occupy the second slot even if there was no source.
    b->order[b->phases++] = (ch & 8) ? SRC_A : IDLE;
    if (ch & 4) b->order[b->phases++] = SRC_B;
    if (ch & 2) b->order[b->phases++] = SRC_C;
    if (ch & 1) b->order[b->phases++] = DEST;
    if (!(ch & 2) && (!(ch & 1) || (b->con1 & (BLTCON1_IFE | BLTCON1_EFE))))
        b->order[b->phases++] = IDLE;
}

static void ocs_result(blitter_t *b)
{
    int desc = b->con1 & BLTCON1_DESC;
    uint32_t a = b->adat;
    if (!b->x) a &= b->afwm;
    if (b->x+1 == b->width) a &= b->alwm;
    int ash = b->con0 >> 12, bsh = b->con1 >> 12;
    uint32_t ahold = desc ? ((a << 16) | b->aold) >> (16-ash)
                          : (((uint32_t)b->aold << 16) | a) >> ash;
    b->aold = a;
    if (b->con0 & BLTCON0_USEB) {
        uint32_t data = b->bdat;
        b->bhold = desc ? ((data << 16) | b->bold) >> (16-bsh)
                        : (((uint32_t)b->bold << 16) | data) >> bsh;
        b->bold = data;
    }
    b->ddat = blit_func(ahold, b->bhold, b->cdat, b->con0 & 255);
    if (b->con1 & (BLTCON1_IFE | BLTCON1_EFE))
        b->ddat = do_fill(b, b->ddat, &b->carry);
    if (b->ddat) b->zero = 0;
    if (b->con0 & BLTCON0_USED) {
        b->dst = b->dpt;
        b->pending = 1;
        b->dpt += desc ? -2 : 2;
    }
    if (++b->x == b->width) {
        int sign = desc ? -1 : 1;
        if (b->con0 & BLTCON0_USEA) b->apt += sign*b->amod;
        if (b->con0 & BLTCON0_USEB) b->bpt += sign*b->bmod;
        if (b->con0 & BLTCON0_USEC) b->cpt += sign*b->cmod;
        if (b->con0 & BLTCON0_USED) b->dpt += sign*b->dmod;
        b->carry = !!(b->con1 & BLTCON1_FCI);
        b->x = 0;
        --b->rows;
    }
}

void ocs_blit_slot(aga_t *a)
{
    blitter_t *b = &a->blt;
    if (b->irq_pipe) {
        if (b->irq_pipe & 1) aga_intreq_set(a, INTF_BLIT);
        b->irq_pipe >>= 1;
        b->copper_irq_pipe >>= 1;
    }
    if (!b->busy && !b->tail) return;
    int launching = b->launch_delay != 0;
    if (launching) {
        --b->launch_delay;
        if (!b->tail) return;
    }
    // A channel-free area blit can load its first internal stage during
    // a bitplane fetch. The second stage and both idle phases still
    // wait for free slots. Use the latched schedule, not live BLTCON0.
    if (a->grant.type == AGA_DMA_BITPLANE && b->startup == 2 && !b->tail && !b->copper_launch &&
        b->phases == 2 && b->order[0] == IDLE && b->order[1] == IDLE) {
        --b->startup;
        return;
    }
    // Idle phases let the CPU through but cannot overlap higher-priority DMA.
    if (a->grant.type) return;
    // A following BLTSIZE may already have loaded new channel registers.
    // Keep the old destination independent until its DMA slot is granted.
    if (b->tail) {
        if (!aga_dma_enabled(a, DMAF_BLTEN)) return;
        if (b->tail == 1) {
            if (a->denied >= 3 && !(a->dmacon & DMAF_BLTPRI)) return;
            aga_trace_at(a, a->hpos, AGA_DMA_BLITTER, BLTDDAT, b->tail_addr);
            chip_wr16(a, b->tail_addr, b->tail_data);
        }
        --b->tail;
        if (!launching && b->startup) --b->startup;
        return;
    }
    if (b->startup) { --b->startup; return; }
    if (!aga_dma_enabled(a, DMAF_BLTEN)) return;
    unsigned op = b->order[b->phase];
    int line = b->line_mode;
    int write = line ? (b->con0 & BLTCON0_USEC) && (!(b->con1 & BLTCON1_SING) || !b->dot)
                     : b->pending;
    if (op != IDLE && (op != DEST || write)) {
        if (a->denied >= 3 && !(a->dmacon & DMAF_BLTPRI)) return;
        uint32_t addr = op == SRC_A ? b->apt : op == SRC_B ? b->bpt :
                        op == SRC_C ? b->cpt : line ? b->dpt : b->dst;
        static const uint16_t reg[] = {0, BLTADAT, BLTBDAT, BLTCDAT, BLTDDAT};
        aga_trace_at(a, a->hpos, AGA_DMA_BLITTER, reg[op], addr);
        int step = (b->con1 & BLTCON1_DESC) ? -2 : 2;
        switch (op) {
        case SRC_A: b->adat = chip_rd16(a, addr); b->apt += step; break;
        case SRC_B: b->bdat = chip_rd16(a, addr); b->bpt += line ? b->bmod : step; break;
        case SRC_C: b->cdat = chip_rd16(a, addr); if (!line) b->cpt += step; break;
        case DEST:
            if (!line) {
                chip_wr16(a, addr, b->ddat);
                b->pending = 0;
            }
        }
    }
    if (++b->phase == b->phases) {
        b->phase = 0;
        if (line) {
            int zero = b->zero;
            blit_line(a, 1);
            b->zero &= zero;
            --b->rows;
        } else ocs_result(b);
    }
    if (!b->rows) {
        // OCS/ECS signal completion on the last main phase. Only area
        // blits with D enabled still need an idle slot and a final write.
        if (b->pending) {
            b->tail_addr = b->dst;
            b->tail_data = b->ddat;
            b->tail = 2;
            b->pending = 0;
        }
        blit_finish(a);
    }
}
