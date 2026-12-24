/* SPDX-License-Identifier: MIT
 * CM5 USB-C debug console. BCM2712 DWC2, device only, polled, no DMA.
 * Emu68 runs big endian, the stock qualification kernel little endian. USB setup and FIFO words are little endian.
 * A single consumer drains the printk mirror. Writers hold print_lock.
 */
#include <stdint.h>
#ifdef STOCK_CM5
#define USB_BASE 0x1000480000ul
#define USB_WORD(v) (v)
#else
#include <support.h>
#include "bm_sd.h"
#define USB_WORD(v) __builtin_bswap32(v)
#define USB_BASE 0xf2e80000ul
#endif

#define BIT(n) (1u << (n))
#define IN(n) (0x900u + (n)*32u)
#define OUT(n) (0xb00u + (n)*32u)
#define FIFO(n) (0x1000u + (n)*4096u)
enum {
    AHB=0x08, USB=0x0c, RESET=0x10, STATUS=0x14, RXPOP=0x20,
    RXDEPTH=0x24, TX0=0x28, ID=0x40, TX1=0x104, TX2=0x108,
    CFG=0x800, CTRL=0x804, POWER=0xe00
};
#define ENABLE BIT(31)
#define CNAK BIT(26)
#define ACTIVE BIT(15)
#define STALL BIT(21)
#define PACKET BIT(19)

static uint32_t rd(unsigned off)
{
    uint32_t v = *(volatile uint32_t *)(USB_BASE + off);
    __asm__ volatile("dmb oshld" ::: "memory");
    return USB_WORD(v);
}
static void wr(unsigned off, uint32_t v)
{
    *(volatile uint32_t *)(USB_BASE + off) = USB_WORD(v);
    __asm__ volatile("dsb sy" ::: "memory");
}
static uint64_t ticks(void)
{
    uint64_t v;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}
static uint64_t hz;
static void pause_ms(unsigned ms)
{
    uint64_t start=ticks();
    while (ticks()-start < hz*ms/1000) __asm__ volatile("yield");
}
static int reset_wait(uint32_t mask, uint32_t want)
{
    uint64_t start=ticks();
    while ((rd(RESET) & mask) != want)
        if (ticks()-start > hz/5) return -1;
    return 0;
}

static uint8_t logbuf[65536];
static uint32_t head, tail, dropped;
void cm5_cdc_put(char c)
{
    uint32_t w=__atomic_load_n(&head, __ATOMIC_RELAXED);
    if (w-__atomic_load_n(&tail, __ATOMIC_ACQUIRE) == sizeof logbuf) {
        __atomic_fetch_add(&dropped,1,__ATOMIC_RELAXED);
        return;
    }
    logbuf[w & 65535] = c;
    __atomic_store_n(&head, w+1, __ATOMIC_RELEASE);
}

/* Laboratory VID/PID only. CDC ACM control and data interfaces.
 * Full speed over the UTMI PHY. EP1 notifications, EP2 bulk. */
static const uint8_t device[] = {
    18,1,0,2,2,0,0,64, 0xfe,0xca,1,0x40,0,1,0,1,0,1
};
static const uint8_t config[] = {
    9,2,67,0,2,1,0,0x80,250,
    9,4,0,0,1,2,2,1,0,
    5,0x24,0,0x10,1, 5,0x24,1,0,1, 4,0x24,2,2, 5,0x24,6,0,1,
    7,5,0x81,3,8,0,16,
    9,4,1,0,2,10,0,0,0,
    7,5,0x02,2,64,0,0, 7,5,0x82,2,64,0,0
};
_Static_assert(sizeof config == 67, "configuration length");
static const uint8_t lang[]={4,3,9,4};
static const uint8_t name[]={14,3,'P',0,'i',0,'4',0,'0',0,'0',0,'0',0};
static uint8_t line[7]={0,0xc2,1,0,0,0,8};
static uint8_t setup[8], configured, opened, set_line;
static const uint8_t *rest;
static unsigned left;

static void send_packet(unsigned ep, const uint8_t *p, unsigned n)
{
    wr(IN(ep)+16, PACKET | n);
    wr(IN(ep),rd(IN(ep)) | ENABLE | CNAK);
    for (unsigned i=0;i<n;i+=4) {
        uint32_t w=0;
        for (unsigned j=0;j<4 && i+j<n;j++) w|=(uint32_t)p[i+j]<<(8*j);
        wr(FIFO(ep),w);
    }
}
static void arm_out(unsigned ep)
{
    wr(OUT(ep)+16, (ep ? 0 : (3u<<29)) | PACKET | 64u);
    wr(OUT(ep),rd(OUT(ep)) | ENABLE | CNAK);
}
static void bus_reset(void)
{
    opened=configured=set_line=left=0;
    wr(CFG,rd(CFG) & ~(127u<<4));
    wr(RESET, BIT(5) | (16u<<6));
    reset_wait(BIT(5),0);
    for (unsigned i=0;i<=2;i++) {
        wr(IN(i)+8,0xffffffffu);
        wr(OUT(i)+8,0xffffffffu);
    }
    wr(IN(0),ACTIVE);
    wr(OUT(0),ACTIVE);
    arm_out(0);
}
static void set_config(void)
{
    wr(IN(1),ACTIVE | BIT(28) | (1u<<22) | (3u<<18) | 8);
    wr(IN(2),ACTIVE | BIT(28) | (2u<<22) | (2u<<18) | 64);
    wr(OUT(2),ACTIVE | BIT(28) | (2u<<18) | 64);
    arm_out(2);
}

static void control(void)
{
    unsigned req=(setup[0]<<8)|setup[1], value=setup[2]|(setup[3]<<8);
    unsigned max=setup[6]|(setup[7]<<8), n=0;
    static const uint8_t zero[2]={0,0};
    const uint8_t *p=zero;
    left=set_line=0;
    wr(IN(0)+8,0xffffffffu);
    wr(IN(0),rd(IN(0)) & ~STALL);
    wr(OUT(0),rd(OUT(0)) & ~STALL);
    switch (req) {
    case 0x8006:
        switch (value) {
        case 0x0100: p=device; n=sizeof device; break;
        case 0x0200: p=config; n=sizeof config; break;
        case 0x0300: p=lang; n=sizeof lang; break;
        case 0x0301: p=name; n=sizeof name; break;
        default: goto stall;
        }
        break;
    case 0x0005:
        wr(CFG,(rd(CFG)&~(127u<<4)) | ((value&127u)<<4));
        break;
    case 0x0009:
        if (value>1) goto stall;
        configured=value;
        opened=0;
        if (value) set_config();
        break;
    case 0x8008: p=&configured; n=1; break;
    case 0x810a: n=1; break;
    case 0x010b: if (value) goto stall; break;
    case 0x8000: case 0x8100: case 0x8200: n=2; break;
    case 0x2120:
        if (max!=7) goto stall;
        set_line=1;
        arm_out(0);
        return;
    case 0xa121: p=line; n=sizeof line; break;
    case 0x2122: opened=value&1; break;
    case 0x2123: break;
    default:
stall:
        wr(IN(0),rd(IN(0))|STALL);
        wr(OUT(0),rd(OUT(0))|STALL);
        return;
    }
    if (n>max) n=max;
    if (n>64) { rest=p+64; left=n-64; n=64; }
    send_packet(0,p,n);
    arm_out(0);
}

/* Pop the payload before handling SETUP complete. Never execute host data. */
static void receive(void)
{
    uint32_t s=rd(RXPOP);
    unsigned ep=s&15, n=(s>>4)&2047, type=(s>>17)&15;
    uint8_t data[64];
    for (unsigned i=0;i<n;i+=4) {
        uint32_t w=rd(FIFO(0));
        if (i<sizeof data)
            for (unsigned j=0;j<4;j++) data[i+j]=(uint8_t)(w>>(8*j));
    }
    if (ep==0 && type==6 && n==8)
        for (unsigned i=0;i<8;i++) setup[i]=data[i];
    if (ep==0 && type==4) control();
    if (ep==0 && type==2 && set_line && n==7) {
        for (unsigned i=0;i<7;i++) line[i]=data[i];
        set_line=0;
        send_packet(0,0,0);
    }
#if defined(PI4000_LAB) && defined(CM5_STORAGE_RO)
    if (opened && ep==2 && type==2 && n<=sizeof data) {
        extern void cm5_lab_receive(const uint8_t *,unsigned,uint32_t);
        cm5_lab_receive(data,n,(uint32_t)(ticks()/(hz/1000)));
        for(unsigned i=0;i<n;i++) ((volatile uint8_t*)data)[i]=0;
    }
#endif
    if (type==3 && (ep==0 || ep==2)) arm_out(ep);
}

static void poll_usb(void)
{
    uint32_t s=rd(STATUS);
    if (s&BIT(12)) { wr(STATUS,BIT(12)); bus_reset(); return; }
    if (s&BIT(13)) { wr(STATUS,BIT(13)); wr(CTRL,rd(CTRL)|BIT(8)); }
    if (s&BIT(4)) { receive(); return; }
    if (rd(IN(0)+8)&1) {
        wr(IN(0)+8,1);
        if (left) { send_packet(0,rest,left); left=0; }
    }
    if (!configured || !opened || (rd(IN(2)) & ENABLE)) return;
    uint32_t r=__atomic_load_n(&tail,__ATOMIC_RELAXED);
    uint32_t n=__atomic_load_n(&head,__ATOMIC_ACQUIRE)-r;
    if (!n) return;
    if (n>63) n=63; /* short packets complete host reads immediately */
    uint8_t data[63];
    for (unsigned i=0;i<n;i++) data[i]=logbuf[(r+i)&65535];
    wr(IN(2)+8,0xffffffffu);
    send_packet(2,data,n);
    __atomic_store_n(&tail,r+n,__ATOMIC_RELEASE);
}

static int start_usb(void)
{
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    /* In USB boot mode the firmware already left a live device controller.
     * Avoid a redundant host power request while CPU0 uses the mailbox. */
#ifndef STOCK_CM5
    extern int native_usb_power_on(uint32_t *);
    uint32_t power=0;
    int rc=(rd(ID)>>16)==0x4f54 ? 0 : native_usb_power_on(&power);
    kprintf("[CDC] power %d ID %08x\n",rc,rd(ID));
#endif
    if ((rd(ID)>>16)!=0x4f54) return -1;
    wr(AHB,0);
    wr(USB,0x40402407u); /* device, UTMI 8-bit, turnaround 9 */
    pause_ms(50);
    wr(POWER,0);
    if (reset_wait(BIT(31),BIT(31))) return -2;
    wr(RESET,1);
    if (reset_wait(1,0)) return -3;
    pause_ms(10);
    wr(CTRL,2); /* soft disconnect */
    wr(CFG,BIT(18)|1);
    wr(RXDEPTH,512);
    wr(TX0,(128u<<16)|512);
    wr(TX1,(64u<<16)|640);
    wr(TX2,(128u<<16)|704);
    wr(RESET,BIT(4));
    if (reset_wait(BIT(4),0)) return -4;
    wr(STATUS,0xffffffffu);
    bus_reset();
    pause_ms(100);
    wr(CTRL,0);
    return 0;
}

#ifdef CM5_IO_TEST
/* POSIX cksum, allowing independent comparison with a read-only Linux run. */
static uint32_t checksum(const uint8_t *p, unsigned n)
{
    uint32_t crc=0;
    unsigned len=n;
    while (n || len) {
        unsigned b;
        if (n) { b=*p++; n--; }
        else { b=len&255; len>>=8; }
        crc^=b<<24;
        for (unsigned i=0;i<8;i++)
            crc=(crc<<1)^((crc>>31)?0x04c11db7u:0);
    }
    return ~crc;
}
static void check_storage(void)
{
    extern void cm5_screen(unsigned,const char *,uint32_t);
    static uint32_t data[1024];
    int rc=bm_sd_init();
    cm5_screen(10,"eMMC init rc",rc);
    cm5_screen(11,"512-byte sectors",bm_sd_sectors());
    kprintf("[IO] init=%d sectors=%u\n",rc,bm_sd_sectors());
    if (rc) return;
    for (unsigned n=1;n<=8;n*=8) {
        rc=bm_sd_read(0,n,data);
        uint32_t sum=rc?0:checksum((uint8_t *)data,n*512);
        kprintf("[IO] read=%u rc=%d cksum=%u\n",n,rc,sum);
        cm5_screen(n==1?12:13,n==1?"LBA0 cksum":"LBA0-7 cksum",sum);
    }
}
#endif

#ifdef STOCK_CM5
int stock_usb_start(void) { return start_usb(); }
void stock_usb_poll(void) { poll_usb(); }
#else
void cm5_cdc_main(void)
{
#ifdef CM5_IO_TEST
    extern void cm5_screen(unsigned,const char *,uint32_t);
    check_storage();
#else
    extern volatile uint8_t frf_usb_boot_ready;
    __atomic_store_n(&frf_usb_boot_ready,1,__ATOMIC_RELEASE);
#endif
    int rc=start_usb();
    kprintf("[CDC] start=%d\n",rc);
#ifdef CM5_IO_TEST
    cm5_screen(14,"USB start rc",rc);
    unsigned seconds=0;
#endif
    uint64_t last=ticks();
    for (;;) {
        if (!rc) poll_usb();
#ifndef CM5_IO_TEST
        extern void bm_rp1_usb_poll(void);
        bm_rp1_usb_poll();
#endif
        if (ticks()-last>=hz) {
            last=ticks();
#ifdef CM5_IO_TEST
            cm5_screen(15,"USB address/config/DTR", (rd(CFG)&0x7f0)<<12 | configured<<8 | opened);
            kprintf("[IO] Pi4000 CM5 seconds=%u dropped=%u\n",++seconds,dropped);
#endif
        }
    }
}
#endif
