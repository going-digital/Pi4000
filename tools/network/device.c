// SPDX-License-Identifier: MIT
#include "sana.h"
#include <hardware/intbits.h>
struct ExecBase *SysBase;
extern void *functab[], init_stub(void), receive_irq(void);
extern ULONG invoke(APTR callback, APTR to, APTR from, ULONG n);
static struct Interrupt irq;
static UBYTE mac[] = NIC_MAC;
static struct Unit unit;
static int online;
static ULONG stats[9];
static UBYTE txbuf[1516], rxbuf[1516];
typedef struct {
    APTR to, from;
    int busy;
} Opener;
static Opener users[8];
static NetReq *queue[96];
static unsigned pending;
const APTR inittab[4] = {(APTR)sizeof(struct Library), functab, 0, init_stub};
struct Library *dev_init(struct Library *d, BPTR seg) {
    (void)seg;
    SysBase = *(struct ExecBase **)4;
    irq.is_Node.ln_Type = NT_INTERRUPT;
    irq.is_Node.ln_Name = NAME;
    irq.is_Node.ln_Pri = -5;
    irq.is_Code = (void *)receive_irq;
    return d;
}
LONG dev_open(struct Library *d, NetReq *r, ULONG number, ULONG flags) {
    (void)flags;
    if (number || REG(ID) != NIC_MAGIC || r->io.io_Message.mn_Length < sizeof *r)
        goto fail;
    for (unsigned i = 0; i < 8; i++) {
        Opener *u = users + i;
        if (u->busy)
            continue;
        u->to = u->from = 0;
        struct TagItem *t = r->manage;
        for (int n = 0; t && t->ti_Tag && n < 64; n++) {
            if (t->ti_Tag == TAG_MORE) {
                t = (struct TagItem *)t->ti_Data;
                continue;
            }
            if (t->ti_Tag == TAG_SKIP) {
                t += t->ti_Data + 1;
                continue;
            }
            if (t->ti_Tag == COPY_TO)
                u->to = (APTR)t->ti_Data;
            if (t->ti_Tag == COPY_FROM)
                u->from = (APTR)t->ti_Data;
            t++;
        }
        u->busy = 1;
        r->manage = u;
        r->io.io_Device = (struct Device *)d;
        r->io.io_Unit = &unit;
        if (!d->lib_OpenCnt++)
            AddIntServer(INTB_VERTB, &irq);
        return r->io.io_Error = 0;
    }
fail:
    return r->io.io_Error = IOERR_OPENFAIL;
}
static void complete(NetReq *r, int error, ULONG wire) {
    r->io.io_Error = error;
    r->wire = wire;
    if (!(r->io.io_Flags & IOF_QUICK))
        ReplyMsg(&r->io.io_Message);
}
static void remove_at(unsigned i, int err, ULONG wire) {
    NetReq *r = queue[i];
    pending--;
    for (; i < pending; i++)
        queue[i] = queue[i + 1];
    complete(r, err, wire);
}
static void flush(APTR owner, unsigned event) {
    for (unsigned i = pending; i--;) {
        NetReq *r = queue[i];
        if (owner && r->manage != owner)
            continue;
        if (event && r->io.io_Command == EVENT) {
            if (r->wire & event)
                remove_at(i, 0, event);
        } else if (event != 8)
            remove_at(i, IOERR_ABORTED, 0);
    }
}
LONG dev_close(struct Library *d, NetReq *r) {
    Disable();
    flush(r->manage, 0);
    ((Opener *)r->manage)->busy = 0;
    Enable();
    if (!--d->lib_OpenCnt) {
        RemIntServer(INTB_VERTB, &irq);
        online = 0;
    }
    return 0;
}
LONG dev_expunge(struct Library *d) {
    (void)d;
    return 0;
}
LONG dev_abort(NetReq *r) {
    LONG status = -1;
    Disable();
    for (unsigned i = 0; i < pending; i++)
        if (queue[i] == r) {
            remove_at(i, IOERR_ABORTED, 0);
            status = 0;
            break;
        }
    Enable();
    return status;
}
void receive_frames(void) {
    for (int budget = 4; budget--;) {
        unsigned n = REG(RECV);
        if (!n)
            return;
        if (n < 14 || n > FRAME_MAX || !online) {
            REG(RECV) = 0;
            continue;
        }
        for (unsigned j = 0; j < n; j += 4) {
            ULONG w = REG(RX + j);
            copy(rxbuf + j, &w, 4);
        }
        REG(RECV) = 0;
        unsigned type = rxbuf[12] * 256 + rxbuf[13], i = 0, orphan = pending;
        for (; i < pending; i++) {
            NetReq *r = queue[i];
            if (r->io.io_Command == CMD_READ && r->type == type)
                break;
            if (r->io.io_Command == ORPHAN && orphan == pending)
                orphan = i;
        }
        if (i == pending)
            i = orphan;
        if (i == pending) {
            stats[5]++;
            continue;
        }
        NetReq *r = queue[i];
        unsigned off = r->io.io_Flags & RAW ? 0 : 14;
        r->io.io_Flags &= ~96;
        r->type = type;
        r->len = n - off;
        copy(r->dst, rxbuf, 6);
        copy(r->src, rxbuf + 6, 6);
        Opener *u = r->manage;
        if (!invoke(u->to, r->data, rxbuf + off, r->len))
            remove_at(i, 1, 6);
        else {
            stats[0]++;
            remove_at(i, 0, 0);
        }
    }
}
static int send(NetReq *r) {
    unsigned off = r->io.io_Flags & RAW ? 0 : 14;
    if (r->len > FRAME_MAX - off || r->len + off < 14)
        return 6;
    if (!REG(SEND))
        return 1;
    Opener *u = r->manage;
    if (!u || !u->from || !invoke(u->from, txbuf + off, r->data, r->len))
        return 3;
    if (off) {
        copy(txbuf, r->dst, 6);
        copy(txbuf + 6, mac, 6);
        txbuf[12] = r->type >> 8;
        txbuf[13] = r->type;
    }
    unsigned n = r->len + off;
    for (unsigned j = 0; j < n; j += 4) {
        ULONG w;
        copy(&w, txbuf + j, 4);
        REG(TX + j) = w;
    }
    REG(SEND) = n;
    stats[1]++;
    return 0;
}
#include "wireless.inc"
void dev_beginio(struct Library *d, NetReq *r) {
    (void)d;
    r->io.io_Message.mn_Node.ln_Type = NT_MESSAGE;
    ULONG wire = 0;
    int err = 0;
    int defer = 0;
    unsigned cmd = r->io.io_Command;
    if (cmd == 0x4000) {
        // NSCMD_DEVICEQUERY uses IOStdReq, whose fields overlap the SANA wire error.
        static const UWORD supported[] = {0x4000,  CMD_READ,  CMD_WRITE, CMD_FLUSH,    QUERY,
                                          ADDRESS, CONFIGURE, BROADCAST, GLOBAL_STATS, EVENT,
                                          ORPHAN,  ONLINE,    OFFLINE,   0xc010,       0xc011,
                                          0xc014,  0};
        struct IOStdReq *req = (struct IOStdReq *)r;
        NSQuery *q = req->io_Data;
        req->io_Actual = 0;
        req->io_Error = IOERR_BADLENGTH;
        if (q && req->io_Length >= sizeof *q) {
            q->format = 0;
            q->type = 7;
            q->subtype = 0;
            q->commands = supported;
            req->io_Actual = q->size = sizeof *q;
            req->io_Error = 0;
        }
        if (!(req->io_Flags & IOF_QUICK))
            ReplyMsg(&req->io_Message);
        return;
    }
    if (cmd == 0xc010 || cmd == 0xc011 || cmd == 0xc014) {
        int status = wireless(r, cmd);
        complete(r, status, 0);
        return;
    }
    Disable();
    switch (r->io.io_Command) {
    case QUERY: {
        Query *q = r->stats;
        if (!q || q->available < 8) {
            err = 3;
            break;
        }
        ULONG n = q->available < sizeof *q ? q->available : sizeof *q;
        Query info = {q->available, n, 0, 0, 48, 1500, 100000000, 1};
        copy(q, &info, n);
        break;
    }
    case ADDRESS:
        copy(r->src, mac, 6);
        copy(r->dst, mac, 6);
        break;
    case GLOBAL_STATS:
        if (r->stats)
            copy(r->stats, stats, sizeof stats);
        else
            err = 3;
        break;
    case CONFIGURE:
    case ONLINE:
        online = 1;
        flush(0, 8);
        break;
    case OFFLINE:
        online = 0;
        flush(0, 16);
        break;
    case EVENT:
        wire = r->wire & (online ? 8 : 16);
        defer = !wire;
        break;
    case CMD_FLUSH:
        flush(r->manage, 0);
        break;
    case CMD_READ:
    case ORPHAN:
        if (!online)
            err = 10;
        else if (!r->manage || !((Opener *)r->manage)->to)
            err = 3;
        else
            defer = 1;
        break;
    case BROADCAST:
        for (int i = 0; i < 6; i++)
            r->dst[i] = 255;
        __attribute__((fallthrough));
    case CMD_WRITE:
        err = online ? send(r) : 10;
        break;
    default:
        err = IOERR_NOCMD;
    }
    if (defer && pending < 96) {
        r->io.io_Flags &= ~IOF_QUICK;
        queue[pending++] = r;
    } else
        complete(r, defer ? 1 : err, wire);
    Enable();
}
