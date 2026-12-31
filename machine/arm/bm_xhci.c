/* bm_xhci.c - Pi4000: USB keyboard and mouse on the Raspberry Pi 4 / Pi 400.
 *
 * The Pi 4's USB sockets (and the Pi 400's own keyboard) hang off a VIA
 * VL805 USB 3 controller behind the BCM2711's PCIe root complex. This file
 * brings the PCIe link up, wakes the VL805 (the firmware loads its code on
 * request), and drives it as a plain xHCI host: devices straight on a root
 * port, HID boot keyboards and mice. Reports go the same way the Pi 3's USB
 * stack sends them (frf_native_keyboard.c, aga_virtual_mouse_update).
 *
 * Runs on core 1 (the Pi 3 kernel has its own USB there). Everything the
 * controller reads or writes by DMA lives in a 2 MB uncached, identity-mapped
 * block right after the AGA frame buffers (start.c), below 1 GB - the
 * BCM2711's PCIe can only reach the low 3 GB.
 *
 * Written from the xHCI 1.2 specification and the BCM2711 register layout.
 * CM5 uses two independent RP1 xHCIs alongside the DWC2 USB-C port.
 * USB 2 hubs are scanned at enumeration time.
 *
 * Compute Module 4: there is no VL805. The CM4's single PCIe lane is left
 * alone for the carrier board (TheA1200plus: an M.2 NVMe slot), and USB goes
 * through the xHCI controller built into the BCM2711 (0x7e9c0000 on /scb).
 * The firmware routes the USB 2 PHY to it with otg_mode=1 in config.txt
 * ([cm4] section). Same xHCI code from xhci_start() on; only the way to the
 * controller differs. DMA on /scb is identity-mapped, as through the PCIe
 * inbound window, so dma_addr() holds for both.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <string.h>
#include <support.h>
#include <devicetree.h>
#include "aga_glue.h"
#include "bm_mouse.h"

/* ---- small helpers ---------------------------------------------------- */

static uint64_t now(void) { uint64_t t; __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t)); return t; }
static uint64_t hz(void) { uint64_t f; __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f)); return f; }
static void udelay(uint32_t us) { uint64_t e = now() + hz() * us / 1000000u + 1; while (now() < e) __asm__ volatile("yield"); }
static void mdelay(uint32_t ms) { udelay(ms * 1000u); }

/* registers and DMA structures are little-endian, the kernel is big-endian */
static inline uint32_t rd(uintptr_t a) { uint32_t v = *(volatile uint32_t *)a; __asm__ volatile("dmb oshld" ::: "memory"); return __builtin_bswap32(v); }
static inline void wr(uintptr_t a, uint32_t v) { __asm__ volatile("dmb oshst" ::: "memory"); *(volatile uint32_t *)a = __builtin_bswap32(v); __asm__ volatile("dsb oshst" ::: "memory"); }
static inline void put(volatile uint32_t *p, uint32_t v) { *p = __builtin_bswap32(v); }
static inline uint32_t get(volatile const uint32_t *p) { return __builtin_bswap32(*p); }

static int logged;                          /* keeps the log short */
#define LOG(...) do { if (logged < 400) { logged++; kprintf(__VA_ARGS__); } } while (0)

/* ---- DMA memory: 2 MB, uncached, physical == virtual ------------------- */

extern uintptr_t aga_chip_base;
extern uint32_t aga_chip_size;
static uintptr_t dma_next, dma_end;
static void *dma_alloc(uint32_t size, uint32_t align)
{
    uintptr_t p = (dma_next + align - 1) & ~(uintptr_t)(align - 1);
    if (p + size > dma_end) return 0;
    dma_next = p + size;
    memset((void *)p, 0, size);
    return (void *)p;
}
static uint64_t dma_addr(const volatile void *p)
{
#ifdef BCM2712
    /* PCIe2 inbound DRAM window in the CM5 IO Board device tree. */
    return 0x1000000000ULL + (uintptr_t)p;
#else
    return (uintptr_t)p;
#endif
}

static uintptr_t xhci;
#ifndef BCM2712
/* ---- BCM2711 PCIe root complex ---------------------------------------- */

#define RC_CFG_VENDOR_SPECIFIC_REG1   0x0188
#define RC_CFG_PRIV1_ID_VAL3          0x043c
#define MISC_MISC_CTRL                0x4008
#define MISC_CPU2PCIE_WIN0_LO         0x400c
#define MISC_CPU2PCIE_WIN0_HI         0x4010
#define MISC_RC_BAR1_LO               0x402c
#define MISC_RC_BAR2_LO               0x4034
#define MISC_RC_BAR2_HI               0x4038
#define MISC_RC_BAR3_LO               0x403c
#define MISC_PCIE_STATUS              0x4068
#define MISC_CPU2PCIE_WIN0_BASE_LIMIT 0x4070
#define MISC_CPU2PCIE_WIN0_BASE_HI    0x4080
#define MISC_CPU2PCIE_WIN0_LIMIT_HI   0x4084
#define MISC_HARD_DEBUG               0x4204
#define EXT_CFG_DATA                  0x8000
#define EXT_CFG_INDEX                 0x9000
#define RGR1_SW_INIT_1                0x9210

#define PCI_WIN_CPU   0x600000000ull         /* the outbound window (DT ranges) */
#define PCI_WIN_PCI   0xf8000000u
#define PCI_WIN_SIZE  0x04000000u

static uintptr_t rc;                         /* root complex registers (virtual) */

static int builtin;                          /* CM4: the BCM2711's own xHCI, no PCIe */

/* a /scb bus address, translated by /scb's ranges, whose parent cell
   start_rpi64.c replaced with the virtual address */
static uintptr_t scb_virt(uint32_t want)
{
    of_node_t *scb = dt_find_node("/scb");
    if (!scb) return 0;
    of_property_t *r = dt_find_property(scb, "ranges");
    if (!r) return 0;
    int ab = (int)dt_get_property_value_u32(scb, "#address-cells", 1, 1);
    int ac = (int)dt_get_property_value_u32(scb->on_parent, "#address-cells", 1, 0);
    int sb = (int)dt_get_property_value_u32(scb, "#size-cells", 1, 1);
    const uint32_t *v = (const uint32_t *)r->op_value;
    int n = r->op_length / 4, st = ab + ac + sb;
    for (int i = 0; i + st <= n; i += st) {
        uint32_t bus = v[i + ab - 1];                                /* device tree cells: big-endian, as we are */
        uint32_t cpu = v[i + ab + ac - 1];
        uint32_t len = v[i + ab + ac + sb - 1];
        if (bus == cpu) continue;                       /* identity ranges were not mapped */
        if (want >= bus && want - bus < len) return (uintptr_t)cpu + (want - bus);
    }
    return 0;
}
static uintptr_t find_rc(void) { return scb_virt(0x7d500000u); }    /* the PCIe root complex */

#define BCM2711_XHCI_BUS 0x7e9c0000u                                /* /scb/xhci@7e9c0000 */

static uintptr_t find_win(void)
{
    of_node_t *ali = dt_find_node("/aliases");
    of_property_t *ap = ali ? dt_find_property(ali, "pcie0") : 0;
    of_node_t *p = (ap && ap->op_value) ? dt_find_node((char *)ap->op_value) : 0;
    of_property_t *vp = p ? dt_find_property(p, "emu68,pci-mmio-virt") : 0;
    if (!vp || vp->op_length < 4) return 0;
    return *(uint32_t *)vp->op_value;                                /* big-endian cell, as we are */
}

/* which controller: the CM4 (board type 0x14) has no VL805. cmdline.txt can
   force either: pi4000.usb=builtin or pi4000.usb=vl805 */
extern uint32_t frf_get_board_revision(void);
static int want_builtin(void)
{
    of_node_t *ch = dt_find_node("/chosen");
    of_property_t *ba = ch ? dt_find_property(ch, "bootargs") : 0;
    if (ba && ba->op_value) {
        if (strstr((const char *)ba->op_value, "pi4000.usb=builtin")) return 1;
        if (strstr((const char *)ba->op_value, "pi4000.usb=vl805")) return 0;
    }
    uint32_t rev = frf_get_board_revision();
    uint32_t type = (rev >> 4) & 0xffu;
    kprintf("[XHCI] board revision %08x, type %02x\n", rev, type);
    return (rev & (1u << 23)) && type == 0x14u;                      /* new-style code, CM4 */
}

static void cfg_select(int bus, int dev, int fn) { wr(rc + EXT_CFG_INDEX, ((uint32_t)bus << 20) | ((uint32_t)dev << 15) | ((uint32_t)fn << 12)); }
static uint32_t cfg_rd(int bus, uint32_t reg) { if (!bus) return rd(rc + reg); cfg_select(bus, 0, 0); return rd(rc + EXT_CFG_DATA + reg); }
static void cfg_wr(int bus, uint32_t reg, uint32_t v) { if (!bus) { wr(rc + reg, v); return; } cfg_select(bus, 0, 0); wr(rc + EXT_CFG_DATA + reg, v); }

static int ibar_size(uint64_t size)          /* BAR / SCB size field: log2 encoded */
{
    int l = 0;
    while ((1ull << l) < size) l++;
    if (l >= 12 && l <= 15) return (l - 12) + 0x1c;
    if (l >= 16 && l <= 37) return l - 15;
    return 0;
}

static int pcie_up(void)
{
    uint32_t st = rd(rc + MISC_PCIE_STATUS);
    LOG("[XHCI] PCIe: status %08x before\n", st);
    /* reset, then bring the bridge and its PHY up */
    wr(rc + RGR1_SW_INIT_1, rd(rc + RGR1_SW_INIT_1) | 3u);          /* PERST, bridge init */
    udelay(200);
    wr(rc + RGR1_SW_INIT_1, rd(rc + RGR1_SW_INIT_1) & ~2u);         /* bridge out of init */
    wr(rc + MISC_HARD_DEBUG, rd(rc + MISC_HARD_DEBUG) & ~(1u << 27));   /* SerDes on */
    udelay(200);
    /* SCB access, UR mode, 128-byte bursts, inbound window 4 GB at PCI 0 */
    int sz = ibar_size(1ull << 32);
    uint32_t mc = rd(rc + MISC_MISC_CTRL);
    mc |= (1u << 12) | (1u << 13);
    mc &= ~(3u << 20);
    mc = (mc & ~(0x1fu << 27)) | ((uint32_t)sz << 27);
    wr(rc + MISC_MISC_CTRL, mc);
    wr(rc + MISC_RC_BAR2_LO, (uint32_t)sz);                         /* PCI address 0, 4 GB */
    wr(rc + MISC_RC_BAR2_HI, 0);
    wr(rc + MISC_RC_BAR1_LO, rd(rc + MISC_RC_BAR1_LO) & ~0x1fu);
    wr(rc + MISC_RC_BAR3_LO, rd(rc + MISC_RC_BAR3_LO) & ~0x1fu);
    /* a PCI-PCI bridge, little-endian */
    wr(rc + RC_CFG_PRIV1_ID_VAL3, (rd(rc + RC_CFG_PRIV1_ID_VAL3) & ~0xffffffu) | 0x060400u);
    wr(rc + RC_CFG_VENDOR_SPECIFIC_REG1, rd(rc + RC_CFG_VENDOR_SPECIFIC_REG1) & ~0xcu);
    /* out of reset: the link */
    wr(rc + RGR1_SW_INIT_1, rd(rc + RGR1_SW_INIT_1) & ~1u);
    mdelay(100);
    uint64_t end = now() + hz() / 5;
    while (now() < end) {
        st = rd(rc + MISC_PCIE_STATUS);
        if ((st & 0x30u) == 0x30u) break;
        mdelay(5);
    }
    LOG("[XHCI] PCIe: status %08x after (link %s)\n", st, (st & 0x30u) == 0x30u ? "up" : "DOWN");
    if ((st & 0x30u) != 0x30u) return -1;
    /* outbound: CPU 0x6_0000_0000 -> PCI 0xf8000000, 64 MB */
    wr(rc + MISC_CPU2PCIE_WIN0_LO, PCI_WIN_PCI);
    wr(rc + MISC_CPU2PCIE_WIN0_HI, 0);
    uint64_t bmb = PCI_WIN_CPU >> 20, lmb = (PCI_WIN_CPU + PCI_WIN_SIZE - 1) >> 20;
    wr(rc + MISC_CPU2PCIE_WIN0_BASE_LIMIT, ((uint32_t)(lmb & 0xfff) << 20) | ((uint32_t)(bmb & 0xfff) << 4));
    wr(rc + MISC_CPU2PCIE_WIN0_BASE_HI, (uint32_t)(bmb >> 12));
    wr(rc + MISC_CPU2PCIE_WIN0_LIMIT_HI, (uint32_t)(lmb >> 12));
    /* the root port: bus 1 behind it, the window forwarded, memory and master */
    cfg_wr(0, 0x18, 0x00010100u);
    cfg_wr(0, 0x20, ((PCI_WIN_PCI + PCI_WIN_SIZE - 1) & 0xfff00000u) | (PCI_WIN_PCI >> 16));
    cfg_wr(0, 0x24, 0x0000fff0u);                                    /* no prefetchable window */
    cfg_wr(0, 0x04, cfg_rd(0, 0x04) | 0x6u);
    uint32_t id = cfg_rd(1, 0x00);
    LOG("[XHCI] PCIe: bus 1 device %04x:%04x, class %08x\n", id & 0xffff, id >> 16, cfg_rd(1, 0x08));
    if ((id & 0xffff) == 0xffff || !id) return -2;
    return 0;
}

/* BAR0 and memory/master on - only after the VL805 notify: the firmware
   resets the chip to load its code, which clears its config space */
static int pcie_bar(void)
{
    uint64_t end = now() + hz();
    uint32_t id;
    while ((((id = cfg_rd(1, 0x00)) & 0xffff) == 0xffff || !id) && now() < end) mdelay(5);
    cfg_wr(1, 0x10, PCI_WIN_PCI);                                    /* BAR0 (64 bit) */
    cfg_wr(1, 0x14, 0);
    cfg_wr(1, 0x04, cfg_rd(1, 0x04) | 0x6u);
    uint32_t bar = cfg_rd(1, 0x10), cmdr = cfg_rd(1, 0x04);
    LOG("[XHCI] VL805: id %08x, BAR0 %08x, command %08x, code version %08x\n", id, bar, cmdr, cfg_rd(1, 0x50));
    return ((bar & ~0xfu) == PCI_WIN_PCI) ? 0 : -1;
}

/* the firmware puts the VL805's code in (Pi 4 boards without its EEPROM) */
extern int aga_mbox_property_slow(uint32_t *buf, uint32_t bytes);
static uint32_t mb[8] __attribute__((aligned(16)));
static void vl805_notify(void)
{
    mb[0] = __builtin_bswap32(7u * 4u); mb[1] = 0;
    mb[2] = __builtin_bswap32(0x00030058u);                         /* NOTIFY_XHCI_RESET */
    mb[3] = __builtin_bswap32(4u); mb[4] = 0;
    mb[5] = __builtin_bswap32(1u << 20);                            /* bus 1, device 0, function 0 */
    mb[6] = 0;
    int rc2 = aga_mbox_property_slow(mb, sizeof mb);
    LOG("[XHCI] VL805: firmware notified (%d, answer %08x/%08x)\n", rc2, __builtin_bswap32(mb[1]), __builtin_bswap32(mb[4]));
}

/* CM4: the built-in controller's power domain (the old firmware interface,
   device 3 = USB, as Linux's raspberrypi-power uses for it): on, wait */
static int usb_power_on(void)
{
    mb[0] = __builtin_bswap32(8u * 4u); mb[1] = 0;
    mb[2] = __builtin_bswap32(0x00028001u);                         /* SET_POWER_STATE */
    mb[3] = __builtin_bswap32(8u); mb[4] = 0;
    mb[5] = __builtin_bswap32(3u);                                  /* device: USB */
    mb[6] = __builtin_bswap32(3u);                                  /* on, wait */
    mb[7] = 0;
    int rc2 = aga_mbox_property_slow(mb, sizeof mb);
    uint32_t st = __builtin_bswap32(mb[6]);
    LOG("[XHCI] USB power domain: %d, answer %08x, state %08x\n", rc2, __builtin_bswap32(mb[1]), st);
    return (st & 1u) ? 0 : -1;
}

#endif
/* ---- xHCI ------------------------------------------------------------- */

#define TRB_NORMAL     1
#define TRB_SETUP      2
#define TRB_DATA       3
#define TRB_STATUS     4
#define TRB_ISOCH      5
#define TRB_LINK       6
#define TRB_ENABLE_SLOT 9
#define TRB_ADDRESS    11
#define TRB_CONFIG_EP  12
#define TRB_EV_TRANSFER 32
#define TRB_EV_CMD     33
#define TRB_EV_PORT    34

struct trb { uint32_t d[4]; };
struct ring { volatile struct trb *t; uint32_t n, i, cyc; };

/* one endpoint we listen to */
struct hidep {
    int slot, dci, kind;                                             /* kind 1 keyboard, 2 mouse */
    struct ring r;
    uint8_t *buf; uint32_t mps;
#ifdef BCM2712
    uint8_t addr, itf;
#endif
    uint8_t last[8];
    struct bm_mouse m;                                               /* v1.35: m.ok = reports in the mouse's own format */
    uint8_t odd;                                                     /* boot reports although we asked for the other */
};
#define MAXEP 8

struct controller {
    uintptr_t op, rt, db;
    uint32_t ports, maxslots, csz, ports_done;
    volatile uint64_t *dcbaa;
    struct ring cmd, evt;
    volatile uint32_t *erst;
    struct hidep eps[MAXEP];
    int neps, running;
#ifdef BCM2712
    uintptr_t alloc_next, alloc_end;
    uint8_t *descriptor;
#endif
#ifdef CM5_USB_SERIAL
    unsigned keys, motion, clicks, wheel, pads;
#endif
};
#ifdef BCM2712
static struct controller hosts[2], *hc;
#else
static struct controller host, *const hc = &host;
#endif

static void ring_init(struct ring *r, uint32_t n, int link)
{
    r->t = dma_alloc(n * 16u, 64);
    r->n = n; r->i = 0; r->cyc = 1;
    if (link) {
        volatile uint32_t *l = r->t[n - 1].d;
        uint64_t a = dma_addr(r->t);
        put(&l[0], (uint32_t)a); put(&l[1], (uint32_t)(a >> 32));
        put(&l[2], 0);
        put(&l[3], (TRB_LINK << 10) | 2u);                           /* toggle cycle, cycle 0 for now */
    }
}
/* one TRB on a ring with a link at its end */
static volatile struct trb *ring_put(struct ring *r, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3)
{
    volatile uint32_t *t = r->t[r->i].d;
    put(&t[0], d0); put(&t[1], d1); put(&t[2], d2);
    __asm__ volatile("dmb oshst" ::: "memory");
    put(&t[3], (d3 & ~1u) | r->cyc);
    volatile struct trb *me = &r->t[r->i];
    if (++r->i == r->n - 1) {                                        /* the link: hand it over, wrap */
        volatile uint32_t *l = r->t[r->n - 1].d;
        put(&l[3], (get(&l[3]) & ~1u) | r->cyc);
        r->i = 0; r->cyc ^= 1;
    }
    return me;
}

static void ring_db(uint32_t slot, uint32_t target) { wr(hc->db + 4u * slot, target); }

/* the next event, or 0 */
static volatile uint32_t *evt_next(void)
{
    volatile uint32_t *e = hc->evt.t[hc->evt.i].d;
    if ((get(&e[3]) & 1u) != hc->evt.cyc) return 0;
    return e;
}
static void evt_done(void)
{
    if (++hc->evt.i == hc->evt.n) { hc->evt.i = 0; hc->evt.cyc ^= 1; }
    uint64_t a = dma_addr(&hc->evt.t[hc->evt.i]);
    wr(hc->rt + 0x20 + 0x18, (uint32_t)a | 8u);                          /* ERDP, busy cleared */
    wr(hc->rt + 0x20 + 0x1c, (uint32_t)(a >> 32));
}

static void hid_report(struct hidep *e, const uint8_t *d, uint32_t n);
static void hid_queue(struct hidep *e)
{
    uint64_t a = dma_addr(e->buf);
    ring_put(&e->r, (uint32_t)a, (uint32_t)(a >> 32), e->mps, (TRB_NORMAL << 10) | (1u << 5) | (1u << 2));   /* IOC, ISP */
    ring_db((uint32_t)e->slot, (uint32_t)e->dci);
}

#ifndef BCM2712
static void ua_event(uint32_t slot, uint32_t dci, uint32_t code, uint64_t trb);
#endif

/* events that come while we wait for one thing: reports go on */
static void evt_other(volatile uint32_t *e)
{
    uint32_t type = (get(&e[3]) >> 10) & 0x3f;
    if (type == TRB_EV_TRANSFER) {
        uint32_t slot = get(&e[3]) >> 24, dci = (get(&e[3]) >> 16) & 0x1f;
        uint32_t code = get(&e[2]) >> 24, left = get(&e[2]) & 0xffffff;
#ifndef BCM2712
        ua_event(slot, dci, code, get(&e[0]) | ((uint64_t)get(&e[1]) << 32));
#endif
        for (int i = 0; i < hc->neps; i++)
            if (hc->eps[i].slot == (int)slot && hc->eps[i].dci == (int)dci) {
                if (code == 1 || code == 13) hid_report(&hc->eps[i], hc->eps[i].buf, hc->eps[i].mps - (left < hc->eps[i].mps ? left : hc->eps[i].mps));
                else LOG("[XHCI] slot %u ep %u: completion %u\n", slot, dci, code);
                hid_queue(&hc->eps[i]);
            }
    } else if (type == TRB_EV_PORT) {
        LOG("[XHCI] port %u changed\n", get(&e[0]) >> 24);
    }
}

/* wait for the event of one TRB (command or the last of a transfer); returns
   the completion code, -1 timeout; *out gets the event's dword 3 */
static int evt_wait(volatile struct trb *trb, int want_type, uint32_t ms, uint32_t *out3)
{
    uint64_t end = now() + hz() * ms / 1000u, a = dma_addr(trb);
    while (now() < end) {
        volatile uint32_t *e = evt_next();
        if (!e) { __asm__ volatile("yield"); continue; }
        uint32_t type = (get(&e[3]) >> 10) & 0x3f;
        uint64_t p = get(&e[0]) | ((uint64_t)get(&e[1]) << 32);
        if (type == (uint32_t)want_type && p == a) {
            uint32_t code = get(&e[2]) >> 24, d3 = get(&e[3]);
            evt_done();
            if (out3) *out3 = d3;
            return (int)code;
        }
        evt_other(e);
        evt_done();
    }
    return -1;
}

static int command(uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t *out3)
{
    volatile struct trb *t = ring_put(&hc->cmd, d0, d1, d2, d3);
    ring_db(0, 0);
    return evt_wait(t, TRB_EV_CMD, 500, out3);
}

/* ---- devices ---------------------------------------------------------- */

struct dev {
    int slot, port, speed;
    struct ring ep0;
    volatile uint8_t *out, *in;                                      /* device and input contexts */
};

static volatile uint32_t *ctx(volatile uint8_t *base, int i) { return (volatile uint32_t *)(base + (uint32_t)i * hc->csz); }

/* a control transfer on endpoint 0; IN data into buf */
static int control(struct dev *d, uint8_t rt_, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void *buf)
{
    uint32_t trt = len ? ((rt_ & 0x80) ? 3u : 2u) : 0u;
    ring_put(&d->ep0, (uint32_t)rt_ | ((uint32_t)req << 8) | ((uint32_t)val << 16), (uint32_t)idx | ((uint32_t)len << 16),
             8, (TRB_SETUP << 10) | (1u << 6) | (trt << 16));
    if (len) {
        uint64_t a = dma_addr(buf);
        ring_put(&d->ep0, (uint32_t)a, (uint32_t)(a >> 32), len, (TRB_DATA << 10) | ((rt_ & 0x80) ? (1u << 16) : 0));
    }
    volatile struct trb *st = ring_put(&d->ep0, 0, 0, 0, (TRB_STATUS << 10) | (1u << 5) | ((len && (rt_ & 0x80)) ? 0 : (1u << 16)));
    ring_db((uint32_t)d->slot, 1);
    return evt_wait(st, TRB_EV_TRANSFER, 1000, 0);
}

static void port_reset(int p)
{
    uintptr_t ps = hc->op + 0x400 + 0x10u * (uint32_t)(p - 1);
    uint32_t v = rd(ps);
    wr(ps, (v & 0x0e00c3e0u & ~(1u << 1)) | (1u << 4) | (0x7fu << 17));   /* PR, clear the change bits, keep PP */
    uint64_t end = now() + hz() / 2;
    while (now() < end && !(rd(ps) & (1u << 21))) mdelay(1);
    v = rd(ps);
    wr(ps, (v & 0x0e00c3e0u & ~(1u << 1)) | (0x7fu << 17));
    mdelay(20);
}

static uint8_t *scratch;                     /* descriptors land here */

/* a device on a root port, or behind a hub (route: the hub ports, 4 bits a
   tier; tt_*: the high-speed hub that translates for a full/low-speed one) */
#ifdef BCM2712
extern volatile uint8_t frf_usb_mouse_present;
#endif
static void setup_device(int rport, uint32_t route, int speed, int tt_slot, int tt_port, int depth);

/* ---- v1.22: a USB sound device (USB Audio Class 1) ----------------------
   Sticks and small boxes: an AudioStreaming interface whose alternate
   setting has an isochronous OUT endpoint taking 16-bit stereo PCM at 48 or
   44.1 kHz. Found at plug-in: the menu then offers "USB" under Ton - Ton-Ausgang.
   Chosen: the same mix as HDMI (aga_hdmi.c's USB ring), one isochronous
   transfer a millisecond, 8 queued. The ring fills at the HDMI clock and
   empties at the USB one, so each packet carries one frame more or less
   when the ring drifts from 12 ms; another rate than HDMI's is resampled
   (linear). Only the first such device; on its own slot, nothing else on
   it is used (its volume buttons neither). */
#ifndef BCM2712
extern volatile int aga_usb_audio_present;
extern void aga_usb_audio_run(int on);
extern uint32_t aga_usb_audio_rate(void), aga_usb_audio_fill(void), aga_usb_audio_take(int16_t *d, uint32_t n);
extern int bm_osd_audio_usb(void);
#define UA_BUFS  16u
#define UA_QUEUE 8u
static struct {
    int found, slot, dci, itf, alt, ep, speed;
    uint32_t mps, rate, ival;
    struct dev d;
    struct ring r;
    uint8_t *buf[UA_BUFS];
    uint32_t next, inflight, acc;
    int on, primed;
    uint32_t in_rate, ph;                                            /* resampling: 16.16 phase */
    int16_t last[2], nxt[2];
    uint32_t under, events;
} ua;

static int ua_probe(struct dev *d, const uint8_t *c, uint32_t total, uint8_t cfgval, uint32_t route, int tt_slot)
{
    if (ua.found) return 0;
    int itf = -1, alt = 0, as = 0, ok = 0, best_itf = -1, best_alt = 0, best_ep = 0;
    uint32_t best_mps = 0, best_ival = 1, rate_ok = 0, best_rates = 0, chans = 0, bits = 0;
    uint32_t want = aga_usb_audio_rate();
    for (uint32_t o = 0; o + 2 <= total && c[o] >= 2; o += c[o]) {
        const uint8_t *x = c + o;
        if (x[1] == 4 && x[0] >= 9) {                                /* interface */
            itf = x[2]; alt = x[3];
            as = x[5] == 1 && x[6] == 2 && x[7] == 0;                /* audio, streaming, UAC 1 */
            ok = 0; rate_ok = 0; chans = bits = 0;
        } else if (as && x[1] == 0x24 && x[2] == 2 && x[0] >= 8 && x[3] == 1) {   /* FORMAT_TYPE I */
            chans = x[4]; bits = x[6];
            uint32_t n = x[7];
            if (!n && x[0] >= 14) {                                  /* a range */
                uint32_t lo = x[8] | x[9] << 8 | (uint32_t)x[10] << 16, hi = x[11] | x[12] << 8 | (uint32_t)x[13] << 16;
                if (lo <= 48000 && hi >= 48000) rate_ok |= 1;
                if (lo <= 44100 && hi >= 44100) rate_ok |= 2;
            } else
                for (uint32_t i = 0; i < n && 8 + 3 * i + 2 < x[0]; i++) {
                    uint32_t f = x[8 + 3 * i] | x[9 + 3 * i] << 8 | (uint32_t)x[10 + 3 * i] << 16;
                    if (f == 48000) rate_ok |= 1;
                    if (f == 44100) rate_ok |= 2;
                }
            ok = chans == 2 && x[5] == 2 && bits == 16 && rate_ok;
        } else if (as && ok && x[1] == 5 && x[0] >= 7 && !(x[2] & 0x80) && (x[3] & 3) == 1 && best_itf < 0) {
            best_itf = itf; best_alt = alt; best_ep = x[2] & 0xf;
            best_mps = (x[4] | x[5] << 8) & 0x7ff; best_ival = x[6] ? x[6] : 1; best_rates = rate_ok;
        }
    }
    if (best_itf < 0) return 0;
    uint32_t rate = (want == 44100 && (best_rates & 2)) ? 44100 : (best_rates & 1) ? 48000 : 44100;
    LOG("[XHCI] USB sound: interface %d alt %d, endpoint %d, %u bytes, %u Hz\n", best_itf, best_alt, best_ep, best_mps, rate);
    control(d, 0x00, 9, cfgval, 0, 0, 0);                            /* SET_CONFIGURATION */
    int c1 = control(d, 0x01, 11, (uint16_t)best_alt, (uint16_t)best_itf, 0, 0);   /* SET_INTERFACE */
    scratch[600] = (uint8_t)rate; scratch[601] = (uint8_t)(rate >> 8); scratch[602] = (uint8_t)(rate >> 16);
    int c2 = control(d, 0x22, 0x01, 0x0100, (uint16_t)best_ep, 3, scratch + 600);   /* SET_CUR sampling frequency */
    /* the endpoint: isochronous OUT */
    memset((void *)d->in, 0, 33u * hc->csz);
    int dci = 2 * best_ep;
    ring_init(&ua.r, 64, 1);
    volatile uint32_t *icc = ctx(d->in, 0), *sl = ctx(d->in, 1), *ec = ctx(d->in, 1 + dci);
    uint32_t iv = d->speed >= 3 ? best_ival - 1 : best_ival - 1 + 3;   /* 2^n x 125 us */
    if (iv > 15) iv = 3;
    uint64_t q = dma_addr(ua.r.t) | 1u;
    put(&ec[0], iv << 16);
    put(&ec[1], (1u << 3) | (best_mps << 16));                       /* isochronous OUT, CErr 0 */
    put(&ec[2], (uint32_t)q); put(&ec[3], (uint32_t)(q >> 32));
    put(&ec[4], 192u | (best_mps << 16));                            /* average TRB length, max ESIT payload */
    put(&icc[1], 1u | (1u << dci));
    put(&sl[0], ((uint32_t)dci << 27) | ((uint32_t)d->speed << 20) | (route & 0xfffff));
    put(&sl[1], (uint32_t)d->port << 16);
    if (tt_slot > 0) put(&sl[2], get(&ctx(d->out, 0)[2]));
    uint64_t ia = dma_addr(d->in);
    int c3 = command((uint32_t)ia, (uint32_t)(ia >> 32), 0, (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), 0);
    LOG("[XHCI] USB sound: SET_INTERFACE %d, rate %d, Configure Endpoint %d\n", c1, c2, c3);
    if (c3 != 1) return 1;
    for (uint32_t i = 0; i < UA_BUFS; i++) ua.buf[i] = dma_alloc(512, 64);
    ua.d = *d; ua.slot = d->slot; ua.dci = dci; ua.itf = best_itf; ua.alt = best_alt; ua.ep = best_ep;
    ua.mps = best_mps; ua.rate = rate; ua.ival = iv; ua.speed = d->speed;
    ua.found = 1;
    aga_usb_audio_present = 1;
    kprintf("[XHCI] USB sound device ready: %u Hz, 16 bit stereo\n", rate);
    return 1;
}

/* a transfer event: one of our packets went out (or was missed) */
static void ua_event(uint32_t slot, uint32_t dci, uint32_t code, uint64_t trb)
{
    if (!ua.found || (int)slot != ua.slot || (int)dci != ua.dci) return;
    ua.events++;
    if (code == 21 || code == 14 || !trb) { ua.under++; return; }    /* ring under/overrun: no TD of ours */
    if (ua.inflight) ua.inflight--;
}

/* one packet: about a millisecond of sound at the device's rate */
static void ua_packet(void)
{
    uint32_t base_n = 0;
    ua.acc += ua.rate;
    base_n = ua.acc / 1000u; ua.acc %= 1000u;
    if (ua.ival > 3) base_n <<= (ua.ival - 3);                      /* a longer interval: more a packet */
    uint32_t in_rate = aga_usb_audio_rate(), fill = aga_usb_audio_fill(), target = in_rate * 12u / 1000u;
    uint32_t n = base_n;
    if (fill > target + in_rate / 250u) n++;                         /* more than 4 ms over: one more */
    else if (fill + in_rate / 250u < target && n > 1) n--;
    if (n * 4u > ua.mps) n = ua.mps / 4u;
    if (n * 4u > 512u) n = 128u;
    uint8_t *b = ua.buf[ua.next % UA_BUFS];
    /* resample in_rate -> ua.rate (equal: a straight copy) */
    static int16_t tmp[2 * 160];
    if (in_rate == ua.rate) {
        uint32_t got = aga_usb_audio_take(tmp, n);
        if (got < n) ua.under++;
        for (uint32_t i = 0; i < n; i++) {
            int16_t l = i < got ? tmp[2 * i] : 0, r = i < got ? tmp[2 * i + 1] : 0;
            b[4 * i] = (uint8_t)l; b[4 * i + 1] = (uint8_t)((uint16_t)l >> 8);
            b[4 * i + 2] = (uint8_t)r; b[4 * i + 3] = (uint8_t)((uint16_t)r >> 8);
        }
    } else {
        uint32_t step = (uint32_t)(((uint64_t)in_rate << 16) / ua.rate);
        for (uint32_t i = 0; i < n; i++) {
            while (ua.ph >= 0x10000u) {
                ua.last[0] = ua.nxt[0]; ua.last[1] = ua.nxt[1];
                int16_t f2[2] = { 0, 0 };
                if (!aga_usb_audio_take(f2, 1)) ua.under++;
                ua.nxt[0] = f2[0]; ua.nxt[1] = f2[1];
                ua.ph -= 0x10000u;
            }
            int32_t w = (int32_t)ua.ph;
            int32_t l = ua.last[0] + (((ua.nxt[0] - ua.last[0]) * w) >> 16), r = ua.last[1] + (((ua.nxt[1] - ua.last[1]) * w) >> 16);
            b[4 * i] = (uint8_t)l; b[4 * i + 1] = (uint8_t)((uint32_t)l >> 8);
            b[4 * i + 2] = (uint8_t)r; b[4 * i + 3] = (uint8_t)((uint32_t)r >> 8);
            ua.ph += step;
        }
    }
    __asm__ volatile("dsb sy" ::: "memory");
    uint64_t a = dma_addr(b);
    ring_put(&ua.r, (uint32_t)a, (uint32_t)(a >> 32), n * 4u, (TRB_ISOCH << 10) | (1u << 5) | (1u << 31));   /* IOC, SIA */
    ua.next++;
    ua.inflight++;
}

/* the loop's turn: start, keep 8 packets queued, stop */
static void ua_service(void)
{
    if (!ua.found) return;
    int want = bm_osd_audio_usb();
    if (want && !ua.on) {
        aga_usb_audio_run(1);
        ua.on = 1; ua.primed = 0; ua.inflight = 0; ua.acc = 0; ua.ph = 0x10000u;
        LOG("[XHCI] USB sound: on\n");
    } else if (!want && ua.on) {
        aga_usb_audio_run(0);
        ua.on = 0;
        LOG("[XHCI] USB sound: off (%u missed)\n", ua.under);
    }
    if (!ua.on) return;
    uint32_t in_rate = aga_usb_audio_rate();
    if (!ua.primed) {                                                /* wait for 12 ms in the ring */
        if (aga_usb_audio_fill() < in_rate * 12u / 1000u) return;
        ua.primed = 1;
    }
    int rang = 0;
    while (ua.inflight < UA_QUEUE) { ua_packet(); rang = 1; }
    if (rang) ring_db((uint32_t)ua.slot, (uint32_t)ua.dci);
}

#endif
/* a USB 2 hub: power its ports, reset what is plugged in, set that up */
static void setup_hub(struct dev *d, uint32_t route, int depth)
{
    int c = control(d, 0xA0, 6, 0x2900, 0, 9, scratch);              /* the hub descriptor */
    int nports = scratch[2];
    LOG("[XHCI] hub on slot %d: %d port(s) (%d)\n", d->slot, nports, c);
    if (c != 1 && c != 13) return;
    if (nports > 15) nports = 15;
    /* the slot is a hub now: its slot context through Configure Endpoint
       (Evaluate Context does not take the Hub fields) */
    memset((void *)d->in, 0, 33u * hc->csz);
    volatile uint32_t *icc = ctx(d->in, 0), *sl = ctx(d->in, 1);
    put(&icc[1], 1u);
    put(&sl[0], get(&ctx(d->out, 0)[0]) | (1u << 26));              /* the device context's slot, Hub */
    put(&sl[1], get(&ctx(d->out, 0)[1]) | ((uint32_t)nports << 24));
    put(&sl[2], get(&ctx(d->out, 0)[2]));
    uint64_t ia = dma_addr(d->in);
    c = command((uint32_t)ia, (uint32_t)(ia >> 32), 0, (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), 0);
    if (c != 1) LOG("[XHCI] hub: Configure Endpoint %d\n", c);
    for (int p = 1; p <= nports; p++) control(d, 0x23, 3, 8, (uint16_t)p, 0, 0);   /* PORT_POWER */
    mdelay(200);
    for (int p = 1; p <= nports; p++) {
        uint8_t *stt = scratch + 512;
        control(d, 0xA3, 0, 0, (uint16_t)p, 4, stt);
        uint32_t st = (uint32_t)(stt[0] | stt[1] << 8);
        if (!(st & 1u)) continue;
        control(d, 0x23, 3, 4, (uint16_t)p, 0, 0);                   /* PORT_RESET */
        uint64_t end = now() + hz() / 2;
        do { mdelay(10); control(d, 0xA3, 0, 0, (uint16_t)p, 4, stt); }
        while (now() < end && !(stt[2] & 0x10));                     /* C_PORT_RESET */
        control(d, 0x23, 1, 20, (uint16_t)p, 0, 0);                  /* clear C_PORT_RESET */
        control(d, 0x23, 1, 16, (uint16_t)p, 0, 0);                  /* clear C_PORT_CONNECTION */
        mdelay(20);
        control(d, 0xA3, 0, 0, (uint16_t)p, 4, stt);
        st = (uint32_t)(stt[0] | stt[1] << 8);
        LOG("[XHCI] hub slot %d port %d: status %04x\n", d->slot, p, st);
        if (!(st & 2u)) continue;
        int sp = (st & (1u << 9)) ? 2 : (st & (1u << 10)) ? 3 : 1;   /* low, high, full */
        int tts = d->speed == 3 && sp != 3 ? d->slot : 0, ttp = tts ? p : 0;
        uint32_t r2 = route | ((uint32_t)p << (4 * depth));
        setup_device(d->port, r2, sp, tts ? tts : -1, ttp, depth + 1);
    }
}

static void setup_device(int rport, uint32_t route, int speed, int tt_slot, int tt_port, int depth)
{
    struct dev d;
    memset(&d, 0, sizeof d);
    d.port = rport;
    d.speed = speed;                                                 /* 1 FS, 2 LS, 3 HS, 4 SS */
    uint32_t d3 = 0;
    int c = command(0, 0, 0, TRB_ENABLE_SLOT << 10, &d3);
    if (c != 1) { LOG("[XHCI] port %d: Enable Slot failed (%d)\n", rport, c); return; }
    d.slot = (int)(d3 >> 24);
    if (tt_slot < 0) tt_slot = tt_port = 0;  /* behind a full-speed hub: no TT to name */
    d.out = dma_alloc(32u * hc->csz, 64);
    d.in = dma_alloc(33u * hc->csz, 64);
    if (!d.out || !d.in) { LOG("[XHCI] out of DMA memory\n"); return; }
    ring_init(&d.ep0, 32, 1);
    hc->dcbaa[d.slot] = __builtin_bswap64(dma_addr(d.out));
    uint32_t mps = d.speed == 4 ? 512 : d.speed == 3 ? 64 : 8;
    volatile uint32_t *icc = ctx(d.in, 0), *slot = ctx(d.in, 1), *ep0 = ctx(d.in, 2);
    put(&icc[1], 3u);                                                /* add slot and EP0 */
    put(&slot[0], (1u << 27) | ((uint32_t)d.speed << 20) | (route & 0xfffff));
    put(&slot[1], (uint32_t)rport << 16);                            /* root hub port */
    if (tt_slot > 0) put(&slot[2], (uint32_t)tt_slot | ((uint32_t)tt_port << 8));
    uint64_t dq = dma_addr(d.ep0.t) | 1u;
    put(&ep0[1], (3u << 1) | (4u << 3) | (mps << 16));               /* CErr 3, control, max packet */
    put(&ep0[2], (uint32_t)dq); put(&ep0[3], (uint32_t)(dq >> 32));
    put(&ep0[4], 8);                                                 /* average TRB length */
    uint64_t ia = dma_addr(d.in);
    c = command((uint32_t)ia, (uint32_t)(ia >> 32), 0, (TRB_ADDRESS << 10) | ((uint32_t)d.slot << 24), 0);
    if (c != 1) { LOG("[XHCI] port %d route %x: Address Device failed (%d)\n", rport, route, c); return; }
    mdelay(10);
    /* the device descriptor's first 8 bytes: its EP0 packet size */
    c = control(&d, 0x80, 6, 0x0100, 0, 8, scratch);
    if (c != 1 && c != 13) { LOG("[XHCI] port %d route %x: GET_DESCRIPTOR failed (%d)\n", rport, route, c); return; }
    if (d.speed < 3 && scratch[7] && scratch[7] != mps) {            /* full speed: fix EP0's max packet */
        mps = scratch[7];
        memset((void *)d.in, 0, 33u * hc->csz);
        put(&icc[1], 2u);
        put(&ep0[1], (3u << 1) | (4u << 3) | (mps << 16));
        put(&ep0[2], (uint32_t)dq); put(&ep0[3], (uint32_t)(dq >> 32));
        put(&ep0[4], 8);
        command((uint32_t)ia, (uint32_t)(ia >> 32), 0, (13u << 10) | ((uint32_t)d.slot << 24), 0);   /* Evaluate Context */
    }
    c = control(&d, 0x80, 6, 0x0100, 0, 18, scratch);
    uint16_t vid = (uint16_t)(scratch[8] | scratch[9] << 8), pid = (uint16_t)(scratch[10] | scratch[11] << 8);
    uint8_t dclass = scratch[4];
    LOG("[XHCI] port %d route %x: slot %d, speed %d, device %04x:%04x, class %02x\n", rport, route, d.slot, d.speed, vid, pid, dclass);
    /* the configuration */
    c = control(&d, 0x80, 6, 0x0200, 0, 9, scratch);
    uint32_t total = (uint32_t)(scratch[2] | scratch[3] << 8);
    if (total > 500) total = 500;
    c = control(&d, 0x80, 6, 0x0200, 0, (uint16_t)total, scratch);
    if (c != 1 && c != 13) { LOG("[XHCI] port %d: configuration unreadable (%d)\n", rport, c); return; }
    uint8_t cfgval = scratch[5];
    if (dclass == 9) {
        control(&d, 0x00, 9, cfgval, 0, 0, 0);                       /* SET_CONFIGURATION */
        if (d.speed == 4) { LOG("[XHCI] USB 3 hub - its USB 2 side is used\n"); return; }
        if (depth >= 3) { LOG("[XHCI] hubs too deep\n"); return; }
        setup_hub(&d, route, depth);
        return;
    }
#ifndef BCM2712
    if (ua_probe(&d, scratch, total, cfgval, route, tt_slot)) return;   /* v1.22: a USB sound device */
#endif
    /* HID boot interfaces and their interrupt IN endpoints */
    struct { int itf, kind, ep, mps, ival, rlen; } want[4];
    int nw = 0, itf = -1, kind = 0, rlen = 0;
    for (uint32_t o = 0; o + 2 <= total && scratch[o] >= 2 && o + scratch[o] <= total; o += scratch[o]) {
        uint8_t *x = scratch + o;
        if (x[1] == 4 && x[0] >= 9) { itf = x[2]; kind = (x[5] == 3 && x[6] == 1 && x[7] <= 2) ? x[7] : 0; rlen = 0;
#ifdef BCM2712
            if (x[5] == 3 && !x[6] && !x[7]) kind = 3;
#endif
        }
        else if (x[1] == 0x21 && x[0] >= 9 && x[6] == 0x22) rlen = x[7] | x[8] << 8;   /* HID: its report descriptor */
        else if (x[1] == 5 && x[0] >= 7 && kind && (x[2] & 0x80) && (x[3] & 3) == 3 && nw < 4) {
            want[nw].itf = itf; want[nw].kind = kind; want[nw].ep = x[2] & 0xf;
            want[nw].mps = (x[4] | x[5] << 8) & 0x7ff; want[nw].ival = x[6]; want[nw].rlen = rlen;
            nw++; kind = 0;
        }
    }
    c = control(&d, 0x00, 9, cfgval, 0, 0, 0);                       /* SET_CONFIGURATION */
    if (!nw) { LOG("[XHCI] port %d route %x: no keyboard or mouse (boot interface)\n", rport, route); return; }
    /* the endpoints into the device's contexts */
    memset((void *)d.in, 0, 33u * hc->csz);
    uint32_t addf = 1u, maxdci = 1;
    int first = hc->neps;
    for (int i = 0; i < nw && hc->neps < MAXEP; i++) {
        struct hidep *e = &hc->eps[hc->neps];
        e->slot = d.slot; e->dci = 2 * want[i].ep + 1; e->kind = want[i].kind;
        e->mps = (uint32_t)(want[i].mps ? want[i].mps : 8);
        if (e->mps > 64) e->mps = 64;
        e->buf = dma_alloc(64, 64);
        ring_init(&e->r, 16, 1);
        addf |= 1u << e->dci;
        if ((uint32_t)e->dci > maxdci) maxdci = (uint32_t)e->dci;
        /* interval: 2^n x 125 us */
        uint32_t iv;
        if (d.speed >= 3) iv = want[i].ival ? (uint32_t)want[i].ival - 1 : 0;
        else { uint32_t fr = want[i].ival ? want[i].ival : 8; iv = 3; while ((1u << (iv + 1)) <= fr * 8 && iv < 10) iv++; }
        volatile uint32_t *ec = ctx(d.in, 1 + e->dci);
        uint64_t q = dma_addr(e->r.t) | 1u;
        put(&ec[0], iv << 16);
        put(&ec[1], (3u << 1) | (7u << 3) | (e->mps << 16));         /* CErr 3, interrupt IN */
        put(&ec[2], (uint32_t)q); put(&ec[3], (uint32_t)(q >> 32));
        put(&ec[4], e->mps | (e->mps << 16));                        /* average TRB length, max ESIT payload */
        /* boot protocol, and a keyboard reports only on change */
        if (e->kind <= 2) control(&d, 0x21, 0x0B, 0, (uint16_t)want[i].itf, 0, 0);
        if (e->kind == 1) control(&d, 0x21, 0x0A, 0, (uint16_t)want[i].itf, 0, 0);
        hc->neps++;
    }
    volatile uint32_t *icc2 = ctx(d.in, 0), *sl = ctx(d.in, 1);
    put(&icc2[1], addf);
    put(&sl[0], (maxdci << 27) | ((uint32_t)d.speed << 20) | (route & 0xfffff));
    put(&sl[1], (uint32_t)rport << 16);
    if (tt_slot > 0) put(&sl[2], (uint32_t)tt_slot | ((uint32_t)tt_port << 8));
    c = command((uint32_t)ia, (uint32_t)(ia >> 32), 0, (TRB_CONFIG_EP << 10) | ((uint32_t)d.slot << 24), 0);
    LOG("[XHCI] port %d route %x: %d HID endpoint(s), Configure Endpoint %d\n", rport, route, nw, c);
    if (c != 1) { hc->neps = first; return; }
    /* v1.35: a mouse with a wheel: its own report format instead of the boot
       protocol, which need not carry the wheel. Last of all and only then
       reports are asked for: if the mouse refuses (that stalls endpoint 0),
       everything above is done and it stays a boot mouse without a wheel. */
    for (int i = first; i < hc->neps; i++) {
        struct hidep *e = &hc->eps[i];
        int len = want[i - first].rlen;
        e->m.ok = 0; e->odd = 0;
#ifdef BCM2712
        if (e->kind == 3) {
            extern int frf_rp1_pad_mount(uint8_t, uint8_t, const uint8_t *, uint16_t);
            e->addr = (uint8_t)(128 + 32 * (hc - hosts) + d.slot);
            e->itf = (uint8_t)want[i - first].itf;
            if (len < 1 || len > 1024 ||
                control(&d, 0x81, 6, 0x2200, e->itf, (uint16_t)len, scratch) != 1 ||
                !frf_rp1_pad_mount(e->addr, e->itf, scratch, (uint16_t)len))
                e->kind = 0;
            continue;
        }
        if (e->kind == 2) frf_usb_mouse_present = 1;
#endif
        if (e->kind != 2 || len < 12 || len > 512) continue;
        c = control(&d, 0x81, 6, 0x2200, (uint16_t)want[i - first].itf, (uint16_t)len, scratch);
        struct bm_mouse m;
        if ((c == 1 || c == 13) && bm_mouse_parse(&m, scratch, (uint32_t)len) && m.need <= e->mps &&
            control(&d, 0x21, 0x0B, 1, (uint16_t)want[i - first].itf, 0, 0) == 1) e->m = m;
        LOG("[XHCI] mouse: descriptor %d bytes (%d), wheel %s\n", len, c, e->m.ok ? "on" : "off - boot protocol");
    }
    for (int i = first; i < hc->neps; i++) {
        if (!hc->eps[i].kind) continue;
        LOG("[XHCI] %s on slot %d endpoint %d\n", hc->eps[i].kind == 1 ? "keyboard" : hc->eps[i].kind == 2 ? "mouse" : "gamepad", d.slot, hc->eps[i].dci / 2);
        hid_queue(&hc->eps[i]);
    }
}

/* ---- reports to the Amiga --------------------------------------------- */

/* the Pi 3 build has these in frf_usb_native.c (with its DWC2 stack) */
#ifdef BCM2712
extern void frf_native_usb_keyboard_boot_report(const uint8_t report[8]);
extern volatile uint8_t frf_usb_mouse_seen, frf_usb_mouse_buttons, frf_usb_mouse_present;
#else
#include "frf_native_keyboard.h"
extern void frf_vcia_keyboard_raw(uint8_t raw);
static struct frf_native_keyboard native_keyboard;
volatile uint8_t frf_usb_mouse_seen, frf_usb_mouse_buttons, frf_usb_mouse_present, frf_usb_boot_ready;
static void native_key_emit(void *c, uint8_t raw) { (void)c; frf_vcia_keyboard_raw(raw); }
void frf_native_usb_keyboard_boot_report(const uint8_t report[8])
{
    frf_native_keyboard_report(&native_keyboard, report, native_key_emit, 0);
}
int frf_usb_arrow_held(int amiga_code)
{
    uint8_t usage = amiga_code == 0x4C ? 0x52 : amiga_code == 0x4D ? 0x51 :
                    amiga_code == 0x4E ? 0x4F : amiga_code == 0x4F ? 0x50 : 0;
    if (!usage) return 1;
    for (unsigned i = 0; i < 6; i++) if (native_keyboard.keys[i] == usage) return 1;
    return 0;
}
int bm_xhci_take_reboot(void) { return frf_native_keyboard_take_reboot(&native_keyboard); }

#endif
extern void aga_virtual_mouse_update(int dx, int dy, unsigned buttons);
extern int frf_vcia_wheel_pair(uint8_t code);
volatile uint8_t bm_xhci_keyboards, bm_xhci_mice;
static void hid_report(struct hidep *e, const uint8_t *d, uint32_t n)
{
#ifdef BCM2712
    if (e->kind == 3 && n) {
        extern void frf_tinyusb_pad_report(uint8_t, uint8_t, const uint8_t *, uint16_t);
        frf_tinyusb_pad_report(e->addr, e->itf, d, (uint16_t)n);
#ifdef CM5_USB_SERIAL
        ++hc->pads;
#endif
        return;
    }
#ifdef CM5_USB_SERIAL
    if (e->kind == 1 && n >= 8) ++hc->keys;
#endif
#endif
    if (e->kind == 1 && n >= 8) {
        uint8_t r[8];
        memcpy(r, d, 8);
        frf_native_usb_keyboard_boot_report(r);
    } else if (e->kind == 2 && e->m.ok) {                            /* v1.35: with the wheel */
        int o[4];
        if (bm_mouse_read(&e->m, d, n, o)) {
            e->odd = 0;
#ifdef CM5_USB_SERIAL
            ++hc->motion;
            if (o[0] != e->last[0]) ++hc->clicks;
            e->last[0] = (uint8_t)o[0];
            if (o[3]) ++hc->wheel;
#endif
            aga_virtual_mouse_update(o[1], o[2], (unsigned)o[0]);
            frf_usb_mouse_seen = 1; frf_usb_mouse_buttons = (uint8_t)o[0];
            int k = o[3] < 0 ? -o[3] : o[3];
            if (k > 8) k = 8;
            while (k-- > 0 && frf_vcia_wheel_pair(bm_wheel_key(o[3]))) ;
        } else if ((n == 3 || n == 4) && n < e->m.need && ++e->odd >= 3) {
            e->m.ok = 0;                                             /* it kept to the boot protocol after all */
            LOG("[XHCI] mouse: sends boot reports - no wheel\n");
        }
    } else if (e->kind == 2 && n >= 3) {
#ifdef CM5_USB_SERIAL
        ++hc->motion;
        if ((d[0] & 7) != e->last[0]) ++hc->clicks;
        e->last[0] = d[0] & 7;
#endif
        aga_virtual_mouse_update((int)(int8_t)d[1], (int)(int8_t)d[2], d[0] & 7u);
        frf_usb_mouse_seen = 1; frf_usb_mouse_buttons = d[0];
    }
}

/* ---- bring-up and the loop -------------------------------------------- */

static int xhci_start(void)
{
    uint32_t cap = rd(xhci), hcs1 = rd(xhci + 4), hcs2 = rd(xhci + 8), hcc1 = rd(xhci + 0x10);
    hc->op = xhci + (cap & 0xff);
    hc->rt = xhci + (rd(xhci + 0x18) & ~0x1fu);
    hc->db = xhci + (rd(xhci + 0x14) & ~3u);
    hc->maxslots = hcs1 & 0xff; hc->ports = hcs1 >> 24; hc->csz = (hcc1 & 4) ? 64 : 32;
    LOG("[XHCI] controller: version %x, %u slots, %u ports, context %u bytes, AC64 %u\n",
        cap >> 16, hc->maxslots, hc->ports, hc->csz, hcc1 & 1);
#ifdef BCM2712
    if (!(hcc1 & 1) || hc->ports > 4 || !hc->maxslots || (cap & 255) < 0x20 ||
        hc->rt >= xhci + 0xff00 || hc->db >= xhci + 0xff00) return -1;
#endif
    if ((cap >> 16) < 0x95 || !hc->ports || hc->ports > 32) return -1;
    /* stop, reset */
    wr(hc->op, rd(hc->op) & ~1u);
    uint64_t end = now() + hz() / 10;
    while (now() < end && !(rd(hc->op + 4) & 1u)) udelay(100);
    wr(hc->op, 2u);
    end = now() + hz();
    while (now() < end && (rd(hc->op) & 2u)) mdelay(1);
    while (now() < end && (rd(hc->op + 4) & (1u << 11))) mdelay(1);
    if (rd(hc->op + 4) & (1u << 11)) {
        LOG("[XHCI] reset timeout: USBCMD %08x USBSTS %08x\n", rd(hc->op), rd(hc->op + 4));
        return -2;
    }
    if (hc->maxslots > 16) hc->maxslots = 16;
    wr(hc->op + 0x38, hc->maxslots);
    /* device context pointers, scratchpad */
    hc->dcbaa = dma_alloc(256 * 8, 64);
    uint32_t nsp = ((hcs2 >> 27) & 0x1f) | (((hcs2 >> 21) & 0x1f) << 5);
    if (!hc->dcbaa || (nsp && nsp > (dma_end - dma_next - 0x30000u) / 4096)) return -1;
    if (nsp) {
        volatile uint64_t *spa = dma_alloc(nsp * 8u, 64);
        for (uint32_t i = 0; i < nsp; i++) spa[i] = __builtin_bswap64(dma_addr(dma_alloc(4096, 4096)));
        hc->dcbaa[0] = __builtin_bswap64(dma_addr(spa));
    }
    uint64_t a = dma_addr(hc->dcbaa);
    wr(hc->op + 0x30, (uint32_t)a); wr(hc->op + 0x34, (uint32_t)(a >> 32));
    /* command ring */
    ring_init(&hc->cmd, 64, 1);
    a = dma_addr(hc->cmd.t) | 1u;
    wr(hc->op + 0x18, (uint32_t)a); wr(hc->op + 0x1c, (uint32_t)(a >> 32));
    /* event ring, one segment */
    ring_init(&hc->evt, 128, 0);
    hc->erst = dma_alloc(16, 64);
    a = dma_addr(hc->evt.t);
    put(&hc->erst[0], (uint32_t)a); put(&hc->erst[1], (uint32_t)(a >> 32)); put(&hc->erst[2], hc->evt.n);
    uintptr_t ir = hc->rt + 0x20;
    wr(ir + 0x08, 1);                                                /* ERSTSZ */
    a = dma_addr(hc->evt.t);
    wr(ir + 0x18, (uint32_t)a); wr(ir + 0x1c, (uint32_t)(a >> 32)); /* ERDP */
    a = dma_addr(hc->erst);
    wr(ir + 0x10, (uint32_t)a); wr(ir + 0x14, (uint32_t)(a >> 32)); /* ERSTBA last */
    wr(ir + 0x00, 0);                                                /* polled, no interrupts */
    /* run */
    wr(hc->op, 1u);
    end = now() + hz() / 10;
    while (now() < end && (rd(hc->op + 4) & 1u)) udelay(100);
    LOG("[XHCI] running: USBSTS %08x\n", rd(hc->op + 4));
    return (rd(hc->op + 4) & 1u) ? -3 : 0;
}


static void scan_ports(void)
{
    for (uint32_t p = 1; p <= hc->ports; p++) {
        uintptr_t ps = hc->op + 0x400 + 0x10u * (p - 1);
        uint32_t v = rd(ps);
        if (!(v & 1u) || (hc->ports_done & (1u << p))) continue;
        hc->ports_done |= 1u << p;
        LOG("[XHCI] port %u: connected, PORTSC %08x\n", p, v);
#ifdef BCM2712
        if (v & (1u << 17)) wr(ps, (v & 0x0e00c3e0u) | (1u << 17));
#endif
        if (!(v & 2u)) { port_reset((int)p); v = rd(ps); }
        if (!(v & 2u)) { LOG("[XHCI] port %u: not enabled after reset (%08x)\n", p, v); continue; }
        setup_device((int)p, 0, (int)((v >> 10) & 0xf), 0, 0, 0);
    }
}

#ifndef BCM2712
void bm_xhci_main(void)
{
    /* a PCIe access that goes wrong raises an SError: on this core it stays
       pending instead of taking the core (and the log with it) down */
    __asm__ volatile("msr daifset, #4" ::: "memory");
    extern volatile uint64_t bm_m68k_start_tick;
    while (!__atomic_load_n(&bm_m68k_start_tick, __ATOMIC_ACQUIRE)) mdelay(10);   /* boot done, mailbox quiet */
    mdelay(200);
    dma_next = aga_chip_base + aga_chip_size + AGA_FB_RESERVE;
    dma_end = dma_next + BM_XHCI_DMA_SIZE - 4096u;                  /* last 4 KB: the mailbox bounce (aga_hvs.c) */
    builtin = want_builtin();
    if (builtin) {
        /* CM4: the PCIe lane belongs to the carrier board's M.2 slot - not touched here */
        xhci = scb_virt(BCM2711_XHCI_BUS);
        kprintf("[XHCI] CM4 USB: built-in xHCI at %p, DMA %p\n", (void *)xhci, (void *)dma_next);
        if (!xhci || !aga_chip_base) { kprintf("[XHCI] built-in xHCI not mapped - no USB\n"); for (;;) __asm__ volatile("wfe"); }
        if (usb_power_on()) kprintf("[XHCI] USB power domain did not report on - trying anyway\n");
        mdelay(20);
    } else {
        rc = find_rc();
        uintptr_t win = find_win();
        kprintf("[XHCI] Pi 4 USB: root complex at %p, window at %p, DMA %p\n", (void *)rc, (void *)win, (void *)dma_next);
        if (!rc || !win || !aga_chip_base) { kprintf("[XHCI] no PCIe - no USB\n"); for (;;) __asm__ volatile("wfe"); }
        if (pcie_up()) { kprintf("[XHCI] PCIe link down - no USB\n"); for (;;) __asm__ volatile("wfe"); }
        for (int t = 0; ; t++) {                                    /* the chip's code: up to three tries */
            vl805_notify();
            mdelay(100);
            if (pcie_bar()) { kprintf("[XHCI] VL805 BAR0 does not stick - no USB\n"); for (;;) __asm__ volatile("wfe"); }
            if (cfg_rd(1, 0x50) || t == 2) break;
            mdelay(200);
        }
        xhci = win;                                                  /* BAR0 = the window's start */
    }
    if (xhci_start()) { kprintf("[XHCI] controller did not start - no USB\n"); for (;;) __asm__ volatile("wfe"); }
    scratch = dma_alloc(1024, 64);
    for (uint32_t p = 1; p <= hc->ports; p++) {                          /* power on */
        uintptr_t ps = hc->op + 0x400 + 0x10u * (p - 1);
        uint32_t v = rd(ps);
        if (!(v & (1u << 9))) wr(ps, (v & 0x0e00c3e0u & ~(1u << 1)) | (1u << 9));
    }
    mdelay(300);
    scan_ports();
    for (int i = 0; i < hc->neps; i++) { if (hc->eps[i].kind == 1) bm_xhci_keyboards++; else bm_xhci_mice++; }
    kprintf("[XHCI] ready: %u keyboard(s), %u mouse/mice\n", bm_xhci_keyboards, bm_xhci_mice);
    extern void bm_pi_reboot(void);
    uint64_t rescan = now() + hz() * 2;
    for (;;) {
        volatile uint32_t *e = evt_next();
        if (e) { evt_other(e); evt_done(); continue; }
        ua_service();                                                /* v1.22: the USB sound device */
        if (bm_xhci_take_reboot()) bm_pi_reboot();
        if (now() > rescan) {                                        /* a device plugged in later */
            rescan = now() + hz() * 2;
            scan_ports();
        }
        udelay(200);
    }
}
#else
/* BCM2712 onboard PCIe2 only. The external PCIe1 link belongs to NVMe.
   Address windows match bcm2712-rpi-cm5-cm5io.dtb. Register definitions:
   Linux drivers/pci/controller/pcie-brcmstb.c, BCM2712 variant. */
#define RP_RC 0xf24b0000u
#define RP_SW 0xf24ba330u /* reset bank 1, PCIe2 is reset line 44 */
#define RP_CAL 0xf24bb500u
static void bridge_update(uintptr_t base, unsigned off, uint32_t clear, uint32_t set)
{
    wr(base + off, (rd(base + off) & ~clear) | set);
}

static int bridge_link(uintptr_t base)
{
    uint32_t status = rd(base + 0x4068);
    return status != 0xffffffff && (status & 0x30) == 0x30;
}

static int bridge_train(uintptr_t base, unsigned reset)
{
    /* Calibrate the SerDes, then assert bridge reset and endpoint PERST. */
    uint64_t end;
    if (base == RP_RC) {
        wr(RP_CAL, rd(RP_CAL) | 1);
        end = now() + hz()/100;
        while (!(rd(RP_CAL + 8) & 1) && now() < end) udelay(25);
        wr(RP_CAL, rd(RP_CAL) & ~1u);
    }
    wr(RP_SW, 1u << reset);
    udelay(200);
    wr(RP_SW + 4, 1u << reset);
    udelay(200);
    bridge_update(base, 0x4304, 1u << 27, 0);
    udelay(200);
    /* BCM2712 PHY PLL settings, MDIO block 0x1600. */
    static const uint16_t pll[][2] = {
        {31,0x1600}, {22,0x50b9}, {23,0xbda1}, {24,0x0094},
        {25,0x97b4}, {27,0x5030}, {28,0x5030}, {30,7}
    };
    for (unsigned i = 0; i < sizeof pll / sizeof pll[0]; ++i) {
        wr(base + 0x1100, pll[i][0]);
        (void)rd(base + 0x1100);
        wr(base + 0x1104, 0x80000000u | pll[i][1]);
        end = now() + hz()/1000;
        while (rd(base + 0x1104) >> 31) {
            if (now() >= end) return -1;
            udelay(10);
        }
    }
    udelay(200);
    bridge_update(base, 0x184c, 255, 0x12);
    bridge_update(base, 0x043c, 0xffffff, 0x060400);
    bridge_update(base, 0xb8, 15, 2); /* Gen 2 link capability and target speed */
    bridge_update(base, 0xdc, 15, 2);
    bridge_update(base, 0x4304, 0x200002, 0);
    bridge_update(base, 0x4064, 0, 4);
    mdelay(100);
    end = now() + hz();
    while (!bridge_link(base)) {
        if (now() >= end) return -2;
        mdelay(5);
    }
    return 0;
}

static int rp_bridge(void)
{
    if (!bridge_link(RP_RC)) {
        int r = bridge_train(RP_RC, 12);
        LOG("[RP1] training=%d link=%08x\n", r, rd(RP_RC+0x4068));
        if (r) return 0;
    }
    wr(RP_RC + 0x18, 0x00010100); /* primary 0, secondary/subordinate 1 */
    wr(RP_RC + 0x9000, 1u << 20); /* endpoint 01:00.0 */
    uintptr_t ep = RP_RC + 0x8000;
    uint32_t id = rd(ep);
    LOG("[RP1] endpoint=%08x BARs=%08x/%08x/%08x\n", id, rd(ep+16), rd(ep+20), rd(ep+24));
    if (id != 0x00011de4) return 0;
    /* 64 GiB inbound at 0x10_00000000, SCB0 size = log2(bytes)-15.
       No MSI window: both xHCIs use polled event rings. */
    wr(ep + 4, 0);
    bridge_update(RP_RC, 0x4008, 0xf8300000u, (21u << 27) | 0x103400);
    bridge_update(RP_RC, 0x402c, 31, 0);
    bridge_update(RP_RC, 0x403c, 31, 0);
    wr(RP_RC + 0x4034, 21);
    wr(RP_RC + 0x4038, 0x10);
    wr(RP_RC + 0x40b4, 1);
    wr(RP_RC + 0x40b8, 0);
    bridge_update(RP_RC, 0x188, 12, 0);
    bridge_update(RP_RC, 0x40a4, 0, (1u << 13) | (1u << 19));
    wr(RP_RC + 0x4170, 0xffffffff);
    /* Map the first 5 MiB from 0x1f_00000000 to bus address zero.
       BAR1 is the 4 MiB peripheral aperture, BAR2 is SRAM. */
    wr(RP_RC + 0x400c, 0);
    wr(RP_RC + 0x4010, 0);
    wr(RP_RC + 0x4070, 4u << 20);
    wr(RP_RC + 0x4080, 0x1f);
    wr(RP_RC + 0x4084, 0x1f);
    wr(RP_RC + 0x20, 4u << 20);
    wr(RP_RC + 4, 6);
    wr(ep + 0x10, 0x410000);
    wr(ep + 0x14, 0);
    wr(ep + 0x18, 0x400000);
    wr(ep + 4, 0x406);
    LOG("[RP1] command=%08x BAR1=%08x\n", rd(ep+4), rd(ep+20));
    return (rd(ep + 4) & 6) == 6 && !(rd(ep + 20) & ~15u);
}

/* The CM5 IO Board exposes one Type-A socket per controller. Recycle
   only the disconnected controller and its own half of the DMA pool. */
#ifdef CM5_NVME
#include "cm5_nvme.inc"
#endif
static void rp_start(unsigned i)
{
    hc = hosts + i;
    memset(hc, 0, sizeof *hc);
    xhci = 0xf2400000u + i * 0x10000u;
    dma_next = aga_chip_base + aga_chip_size + AGA_FB_RESERVE + i * (BM_XHCI_DMA_SIZE / 2);
    dma_end = dma_next + BM_XHCI_DMA_SIZE / 2 - 4096u;
#ifdef CM5_NVME
    if (!i) dma_end -= NV_POOL;
#endif
    LOG("[RP1] host %u cap=%08x DMA=%08x\n", i, rd(xhci), (uint32_t)dma_next);
    int rc = xhci_start();
    if (rc) { LOG("[RP1] start failed %d\n", rc); return; }
    hc->descriptor = dma_alloc(1024, 64);
    hc->alloc_next = dma_next;
    hc->alloc_end = dma_end;
    hc->running = 1;
    for (unsigned p = 0; p < hc->ports; ++p) {
        uintptr_t ps = hc->op + 0x400 + 16 * p;
        uint32_t v = rd(ps);
        if (!(v & (1u << 9))) wr(ps, (v & 0x0e00c3e0u) | (1u << 9));
    }
}

static void rp_scan(unsigned i)
{
    for (unsigned p = 1; p <= hc->ports; ++p) {
        if (!(hc->ports_done & (1u << p))) continue;
        uint32_t ps = rd(hc->op + 0x400 + 16 * (p - 1));
        if ((ps & 1) && !(ps & (1u << 17))) continue;
        LOG("[RP1] host %u disconnected\n", i);
        for (int j = 0; j < hc->neps; ++j) {
            struct hidep *e = hc->eps + j;
            if (e->kind == 1) {
                extern void frf_native_usb_keyboard_force_release(void);
                frf_native_usb_keyboard_force_release();
            } else if (e->kind == 2) {
                frf_usb_mouse_buttons = 0;
                aga_virtual_mouse_update(0, 0, 0);
            } else if (e->kind == 3) {
                extern void frf_tinyusb_pad_unmount(uint8_t, uint8_t);
                frf_tinyusb_pad_unmount(e->addr, e->itf);
            }
        }
        rp_start(i);
        return;
    }
    dma_next = hc->alloc_next;
    dma_end = hc->alloc_end;
    scratch = hc->descriptor;
    scan_ports();
    hc->alloc_next = dma_next;
}

#ifdef CM5_IO_FAN
/* Official CM5 IO Board only. Inverted PWM on GPIO45. Hold low for
   full cooling during startup and on any sensor failure.
   GPIO29 is a tach input. Never enable its output driver. */
static void fan_start(void)
{
    const unsigned pwm = 45 - 34, tach = 29 - 28;
    wr(0xf2437000u, 1u << pwm);            /* RIO2 OUT clear */
    wr(0xf2438004u + 4*pwm, 0x10);        /* 4 mA, no pull */
    wr(0xf2430004u + 8*pwm, 5);           /* SYS_RIO */
    wr(0xf2436004u, 1u << pwm);           /* RIO2 OE set */
    wr(0xf242b004u, 1u << tach);          /* RIO1 OE clear */
    wr(0xf242c004u + 4*tach, 0xca);       /* input, pull up, Schmitt, output disabled */
    wr(0xf2424004u + 8*tach, 5);
    /* PWM1 channel 3, 50 MHz XOSC / 2000 = 25 kHz. Keep the pin
       on the preloaded low RIO output until tach and sensor are valid. */
    wr(0xf2439084, 0);
    udelay(10);
    wr(0xf2439088, 1);
    wr(0xf243908c, 0);
    wr(0xf2439084, 0x841);
    wr(0xf2486044, 0x109);
    wr(0xf2486048, 2000);
    wr(0xf2486050, 2000);
    wr(0xf2486000, rd(0xf2486000) | 0x80000008);
    LOG("[FAN] GPIO45 full speed, GPIO29 tach input\n");
}

#include "cm5_fan.h"
static uint32_t duty = 100, fan_fault, fan_boost;
static void fan_sample(uint64_t t)
{
    static uint64_t since;
    static unsigned last, pulses, started;
    unsigned level = (rd(0xf2428008u) >> 1) & 1;
    if (!since) since = t;
    else if (level && !last) pulses++;
    last = level;
    /* Test cooling briefly at startup, then use five-second windows. */
    if (t - since >= hz() * (started ? 5 : 1)) {
        started = 1;
        unsigned ms = (unsigned)((t-since)*1000/hz());
        unsigned drive = duty;
        extern int aga_soc_status(uint32_t *, uint32_t *);
        uint32_t mc = 0, flags = 0;
        int failed = aga_soc_status(&mc, &flags);
        fan_fault = failed || !mc || mc > 125000 || (flags & 15) ||
                    cm5_fan_stalled(drive, pulses, ms);
        duty = cm5_fan_duty(mc, duty, fan_fault || fan_boost);
        if (fan_boost) fan_boost--;
        if (!duty || duty == 100) {
            /* GPIO45 is inverted. Preload RIO before switching the mux. */
            wr(duty ? 0xf2437000u : 0xf2436000u, 1u << (45-34));
            wr(0xf243005c, 5);
        } else {
            wr(0xf2486050, duty * 20);
            wr(0xf2486000, rd(0xf2486000) | 0x80000008);
            wr(0xf243005c, 0);
        }
#ifdef PI4000_LAB
        extern void lab_tach(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
        lab_tach(pulses, ms, drive, duty, fan_fault);
#endif
        /* Sampled edges can be missed during long USB transactions. */
        LOG("[FAN] tach edges=%u ms=%u\n", pulses, (unsigned)((t-since)*1000/hz()));
        pulses = 0;
        since = t;
    }
}
#endif

#ifdef CM5_NVME
static int internal_up;
#ifdef CM5_JOBS
#include "cm5_scale_probe.h"
static unsigned scaled;
#endif
void cm5_storage_start(void)
{
    if (!aga_chip_base || rd(0xf24ac068u)==0xffffffff || !rp_bridge()) return;
    internal_up=1;
#ifdef CM5_IO_FAN
    fan_start();
#endif
    nv_init();
#ifdef CM5_JOBS
    scaled = cm5_scale_probe(1280,720,16) | (cm5_scale_probe(1280,720,32)<<1) |
             (cm5_scale_probe(1920,1080,16)<<2) | (cm5_scale_probe(1920,1080,32)<<3);
#endif
}
#endif

/* Core 1 owns both controllers. Never block guest startup on an absent
   PCIe link. USB-C can run the serial console or the DWC2 host stack. */
void bm_rp1_usb_poll(void)
{
    extern volatile uint64_t bm_m68k_start_tick;
    static uint64_t next, scan;
    static int started;
    uint64_t t = now();
    if (t < next) return;
    next = t + hz() / 5000;
    if (!started) {
        if (!__atomic_load_n(&bm_m68k_start_tick, __ATOMIC_ACQUIRE)) return;
        started = 1;
#ifdef CM5_NVME
        if (!internal_up) return;
#else
        uint32_t link = rd(0xf24ac068u);
        LOG("[RP1] PCIe2 status=%08x\n", link);
        if (!aga_chip_base || link == 0xffffffff || !rp_bridge()) return;
#ifdef CM5_IO_FAN
        fan_start();
#endif
#endif
        for (unsigned i = 0; i < 2; ++i) rp_start(i);
        scan = now() + hz() / 3;
    }
#ifdef CM5_IO_FAN
    if (scan) fan_sample(now());
#endif
    for (unsigned i = 0; i < 2; ++i) {
        hc = hosts + i;
        if (!hc->running) continue;
        for (int batch = 0; batch < 16; ++batch) {
            volatile uint32_t *e = evt_next();
            if (!e) break;
            evt_other(e);
            evt_done();
        }
        if (t >= scan) {
            rp_scan(i);
#ifdef CM5_USB_SERIAL
            if (hc->keys || hc->motion || hc->pads) {
                kprintf("[RP1] host=%u keyboard=%u mouse=%u buttons=%u wheel=%u pad=%u\n",
                        i, hc->keys, hc->motion, hc->clicks, hc->wheel, hc->pads);
                hc->keys = hc->motion = hc->clicks = hc->wheel = hc->pads = 0;
            }
#endif
        }
    }
    if (t >= scan) scan = now() + hz();
}
#endif

#if defined(CM5_JOBS) && defined(CM5_NVME) && defined(CM5_IO_FAN)
unsigned cm5_platform(uint32_t *v, unsigned boost, uint32_t nonce)
{
    extern uint32_t cm5_output_size(void);
    extern unsigned cm5_lab_standard;
    extern uint32_t aga_audio_rate(void);
    extern void bm_osd_ntsc_set(int);
#ifdef CM5_NVME_CHECK
    if (boost>=4) return nv_qualification(v,boost,nonce);
#else
    (void)nonce;
    /* Fixed read-only sweep for the thermal soak. Never share the
       controller queue with an attached Amiga hardfile. */
    if (boost==8 && nv.stage==10 && nv.ready && !nv.guest && nv.consistent) {
        unsigned n=4096u>>nv.shift;
        volatile uint32_t *data=nv.mem+4096;
        for (unsigned k=0;k<16;k++) {
            uint64_t lba=(nv.tests%512)*n;
            if (!nv_transfer(lba,n,4) || !nv_transfer(lba,n,5)) {
                nv.consistent=0;
                break;
            }
            for (unsigned j=0;j<1024;j++)
                if (data[j]!=data[1024+j]) nv.consistent=0;
            if (!nv.consistent) break;
            nv.tests++;
        }
    }
#endif
    if (boost==1) fan_boost=2;
    if (boost==2 || boost==3) bm_osd_ntsc_set(boost==3);
    uint32_t values[]={duty,fan_fault,nv.stage,nv.id,nv.cls,nv.link,nv.cap,nv.hi,
        nv.error,nv.ns,nv.shift,nv.blocks>>32,nv.blocks,nv.tests,nv.elapsed,nv.consistent,
        scaled,__atomic_load_n(&cm5_lab_standard,__ATOMIC_ACQUIRE),aga_audio_rate(),
        aga_diag_ctr[AGA_D_HDMI_STATE],aga_diag_ctr[AGA_D_HDMI_DMA_CH],
        aga_diag_ctr[AGA_D_HDMI_RESYNCS],aga_diag_ctr[AGA_D_HDMI_MAI_ERRS],
        aga_diag_ctr[AGA_D_HDMI_SCAN_MOVES],nv.sector_checks,cm5_output_size()};
    memcpy(v, values, sizeof values);
    return sizeof values / sizeof values[0];
}
#endif
