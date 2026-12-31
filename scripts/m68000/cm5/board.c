// SPDX-License-Identifier: GPL-2.0-only
// CM5 IO Board, BCM2712 D0. Standalone EL2 image. No storage driver.
#include "stock.h"
#include "aga_glue.h"
#include "cm5_pixels.h"
#include <stdlib.h>
#include <errno.h>
#include <sys/stat.h>

// newlib has no filesystem or subprocesses in this RAM-only target.
int _write(int fd,const void *data,size_t n) { return -1; }
int _read(int fd,void *data,size_t n) { return -1; }
int _close(int fd) { return -1; }
int _fstat(int fd,struct stat *s) { return -1; }
int _isatty(int fd) { return 0; }
int _lseek(int fd,int off,int whence) { return -1; }
int _getpid(void) { return 1; }
int _kill(int pid,int sig) { return -1; }


static inline uint64_t ticks(void)
{
    uint64_t n;
    __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(n));
    return n;
}

static uint64_t hz;
static uint64_t l1[512] __attribute__((aligned(4096)));
static uint64_t ram[512] __attribute__((aligned(4096)));

static void map_memory(void)
{
    // 39-bit VA, 4 KiB tables, 40-bit PA. Cache only the first 128 MiB.
    // Media, DMA arena and firmware framebuffer use normal uncached memory.
    l1[0]=(uintptr_t)ram|3;
    for (unsigned i=0;i<512;++i)
        ram[i]=((uint64_t)i<<21)|0x701|(i<64 ? 0 : 4);
    for (unsigned i=64;i<66;++i) l1[i]=((uint64_t)i<<30)|0x409;
    uint64_t ctl;
    __asm__ volatile("dsb sy; msr mair_el2,%1; msr ttbr0_el2,%2; msr tcr_el2,%3;"
                     "isb; tlbi alle2; ic iallu; dsb sy; isb; mrs %0,sctlr_el2"
                     :"=r"(ctl):"r"(0x0444ffULL),"r"(l1),"r"(0x80823519ULL):"memory");
    ctl=(ctl & ~2ULL)|0x1005;
    __asm__ volatile("msr sctlr_el2,%0; isb"::"r"(ctl):"memory");
}

extern char end[], __eh_begin[];
extern void __register_frame(void *);
extern void (*__init_array_start[])(void), (*__init_array_end[])(void);
void *__dso_handle;
void *_sbrk(ptrdiff_t n)
{
    static uintptr_t pos=(uintptr_t)end;
    uintptr_t old=pos;
    if (n > (ptrdiff_t)(0x7e00000-pos) || n < -(ptrdiff_t)(pos-(uintptr_t)end)) {
        errno=ENOMEM;
        return (void *)-1;
    }
    pos+=n;
    return (void *)old;
}

static uint32_t *const msg=(void *)0x9000000;
static int mailbox(const uint32_t *request, unsigned bytes)
{
    volatile uint32_t *mb=(void *)0x107c013880ULL;
    memcpy(msg,request,bytes);
    msg[0]=bytes;
    uint32_t token=(uintptr_t)msg|8;
    __asm__ volatile("dsb sy":::"memory");
    uint64_t limit=ticks()+hz;
    while (mb[14] & 0x80000000u) if (ticks()>limit) return 0;
    mb[8]=token;
    do {
        if (ticks()>limit) return 0;
    } while ((mb[6]&0x40000000) || mb[0]!=token);
    __asm__ volatile("dsb sy":::"memory");
    return msg[1]==0x80000000;
}

static uint8_t *fb;
static unsigned stride, width, height, depth, view, left;
static int swap;
static int allocate_display(unsigned w,unsigned h,unsigned bits)
{
    uint32_t req[]={0,0,0x48003,8,0,w,h,0x48004,8,0,w,h,
        0x48005,4,0,bits,0x40001,8,0,64,0,0x40008,4,0,0,0};
    if (!mailbox(req,sizeof req)) return 0;
    uint32_t base=msg[19]&0x3fffffff;
    // Use the negotiated depth and byte pitch. Keep scanout clear of
    // the cached kernel, media and audio arena in the low 256 MiB.
    if (msg[5]!=w || msg[6]!=h || msg[10]!=w || msg[11]!=h ||
        base<0x10000000 || !cm5_valid_fb(base,msg[20],msg[24],w,h,msg[15])) return 0;
    fb=(void *)(uintptr_t)base;
    stride=msg[24];
    depth=msg[15];
    width=w;
    height=h;
    view=h*25/18;
    if (view>w-280) view=w-280;
    left=(w-view)/2;
    memset(fb,0,stride*h);
    uint32_t order[]={0,0,0x40006,4,0,0,0};
    swap=mailbox(order,sizeof order) && msg[4]==0x80000004u && msg[5]==1;
    return 1;
}

static int display(void)
{
    uint32_t query[]={0,0,0x40003,8,0,0,0,0};
    if (mailbox(query,sizeof query) && msg[4]==0x80000008u) {
        unsigned w=msg[5], h=msg[6];
        if (w>=640 && w<=CM5_LINE_MAX && h>=480 && h<=1080 &&
            (allocate_display(w,h,32) || allocate_display(w,h,16))) return 1;
    }
    return allocate_display(1280,720,32) || allocate_display(1280,720,16);
}

static void plot(unsigned x,unsigned y,uint32_t rgb)
{
    uint8_t *line=fb+y*stride;
    uint32_t px=cm5_pixel(rgb,swap);
    if (depth==32) ((uint32_t *)line)[x]=px;
    else ((uint16_t *)line)[x]=cm5_565(px);
}

static uint32_t be_word(const uint8_t *p)
{
    uint32_t word;
    memcpy(&word,p,4);
    return __builtin_bswap32(word);
}

// Read only the firmware-provided DMA40 channel mask. A missing or
// malformed DTB disables sound. The RAM test config fixes its address.
static uint32_t dma_channels(const uint8_t *dt)
{
    uint32_t size=be_word(dt+4), nodes=be_word(dt+8), strings=be_word(dt+12);
    uint32_t sn=be_word(dt+32), nn=be_word(dt+36);
    if (be_word(dt)!=0xd00dfeed || size<40 || size>0x100000 ||
        nodes>size || strings>size || nn>size-nodes || sn>size-strings) return 0;
    const uint8_t *p=dt+nodes, *limit=p+nn;
    int dma=0;
    while (limit-p>=4) {
        unsigned tag=be_word(p);
        p+=4;
        if (tag==1) {
            const uint8_t *nul=memchr(p,0,limit-p);
            if (!nul) break;
            dma=!strcmp((const char *)p,"dma@10600");
            size_t n=((size_t)(nul-p)+4)&~3u;
            if (n>(size_t)(limit-p)) break;
            p+=n;
        } else if (tag==2) {
            dma=0;
        } else if (tag==3) {
            if (limit-p<8) break;
            unsigned len=be_word(p), key=be_word(p+4);
            p+=8;
            if (len>(size_t)(limit-p) || key>=sn) break;
            const char name[]="brcm,dma-channel-mask";
            if (dma && len==4 && sn-key>=sizeof name &&
                !memcmp(dt+strings+key,name,sizeof name)) return be_word(p);
            unsigned padded=(len+3)&~3u;
            if (padded>(size_t)(limit-p)) break;
            p+=padded;
        } else if (tag!=4) break;
    }
    return 0;
}

uint32_t aga_audio_rate(void) { return 48000; }
int get_edid_block(uint32_t block, uint8_t *out)
{
    uint32_t req[40]={0,0,0x30020,136,0,block};
    if (!mailbox(req,sizeof req) || msg[4]!=0x80000088u || msg[6]) return -1;
    memcpy(out,msg+7,128);
    return 0;
}
void kprintf(const char *fmt, ...) { (void)fmt; }
static unsigned audio_state, audio_errors;
void aga_diag_set(int index, uint32_t v)
{
    if (index==AGA_D_HDMI_STATE) audio_state=v;
}
void aga_diag_inc(int index)
{
    if (index==AGA_D_HDMI_MAI_ERRS) ++audio_errors;
}
extern uint32_t aga_hdmi_audio_resyncs(void);

// The right margin remains visible even when the guest display goes black.
static void number(unsigned row, unsigned n)
{
    static const uint16_t glyph[]={0x7b6f,0x2492,0x73e7,0x73cf,0x5bc9,
                                   0x79cf,0x79ef,0x7249,0x7bef,0x7bcf};
    for (int digit=0;digit<8;++digit,n/=10)
        for (int y=0;y<20;++y)
            for (int x=0;x<12;++x) {
                unsigned bit=(glyph[n%10]>>(14-3*(y/4)-x/4))&1;
                plot(width-20-16*digit+x,40+row*32+y,bit ? 0xffffff : 0);
            }
}

static void report(aga_t *a,const struct stock_stats *stats)
{
    static unsigned max_temp;
    uint32_t req[]={0,0,0x30006,8,0,0,0,0};
    if (mailbox(req,sizeof req) && msg[4]==0x80000008u && msg[6]>max_temp)
        max_temp=msg[6];
    number(0,aga_frame_count(a));
    number(1,stats->worst*1000000/hz);
    number(2,stats->late);
    number(3,audio_state);
    number(4,audio_errors);
    number(5,aga_hdmi_audio_resyncs());
    number(6,max_temp);
}

static void present(aga_t *a)
{
    const uint32_t *src=aga_framebuffer(a);
    unsigned lines=a->completed_height*(a->weave_done ? 2 : 1);
    for (unsigned y=0;y<height;++y)
        cm5_copy_row(fb+y*stride+left*(depth/8),src+(y*lines/height)*AGA_OUT_W,
                     view, (AGA_OUT_W<<16)/view,depth,swap);
    __asm__ volatile("dsb sy":::"memory");
}

#ifdef STOCK_CDC
extern int stock_usb_start(void);
extern void stock_usb_poll(void);
extern void cm5_cdc_put(char);
extern unsigned stock_audio_lead(unsigned *,unsigned *,unsigned *);
static int connected;
static void field_log(unsigned field,uint64_t elapsed,uint64_t work,
                      uint64_t due,unsigned cck,unsigned samples)
{
    unsigned pos,size,rate;
    unsigned lead=stock_audio_lead(&pos,&size,&rate);
    uint64_t values[]={field,hz,elapsed,work,due,cck,samples,audio_state,
                       audio_errors,aga_hdmi_audio_resyncs(),pos,size,rate,lead};
    for (unsigned i=0;i<sizeof values/sizeof *values;i++) {
        char buf[20];
        unsigned n=0;
        uint64_t v=values[i];
        do { buf[n++]='0'+v%10; v/=10; } while (v);
        if (i) cm5_cdc_put(',');
        while (n) cm5_cdc_put(buf[--n]);
    }
    cm5_cdc_put('\n');
    for (int i=0;i<4;i++) stock_usb_poll();
}
#endif

__attribute__((noinline)) void stock_main(void)
{
    __asm__ volatile("mrs %0,cntfrq_el0":"=r"(hz));
#ifdef STOCK_CDC
    connected=stock_usb_start()==0;
    if (connected) {
        uint64_t until=ticks()+hz*2;
        while (ticks()<until) stock_usb_poll();
    }
#endif
    if (!display()) return;
    __register_frame(__eh_begin);
    for (void (**f)(void)=__init_array_start;f<__init_array_end;++f) (*f)();
    const uint8_t *blob=(void *)0x8000000;
    uint32_t sizes[2];
    memcpy(sizes,blob+12,sizeof sizes);
    a500 *m=stock_open(blob,24ULL+sizes[0]+sizes[1]);
    if (!m || cpu00_reset(m->cpu)) {
        for (unsigned y=0;y<24;y++)
            for (unsigned x=0;x<width;x++) plot(x,y,0xff0000);
        return;
    }
    if (dma_channels((void *)0x18000000) & (1u<<7)) {
        aga_hdmi_boot((void *)0xa000000,0xa000000);
        aga_hdmi_enable(1);
    }
    struct stock_stats stats={0};
    const unsigned clock=m->aga->ntsc_strap ? 3579545 : 3546895;
    uint64_t deadline=ticks(), fraction=0;
#ifdef STOCK_CDC
    uint64_t epoch=deadline;
#endif
    for (;;) {
        uint64_t start=ticks();
        int16_t pcm[2048];
        int n=stock_field(m,pcm);
        if (n<0) break;
        aga_hdmi_feed(pcm,n);
        aga_hdmi_service();
        present(m->aga);
        uint64_t finish=ticks();
        stock_measure(&stats,finish-start,hz,m->aga);
        fraction+=hz*aga_last_frame_cck(m->aga);
        deadline+=fraction/clock;
        fraction%=clock;
#ifdef STOCK_CDC
        if (connected) field_log(aga_frame_count(m->aga),finish-epoch,finish-start,
                                 deadline-epoch,aga_last_frame_cck(m->aga),n);
#endif
        if (!(aga_frame_count(m->aga)%100)) report(m->aga,&stats);
        // The link guard needs scan samples 1–2 ms apart, then two
        // closely spaced reads before it can safely touch HDMI registers.
        while (ticks()<deadline) {
            aga_hdmi_service();
#ifdef STOCK_CDC
            if (connected) stock_usb_poll();
#endif
            __asm__ volatile("yield");
        }
        if (ticks()>deadline+hz/10) deadline=ticks();
    }
    aga_hdmi_enable(0);
}
volatile int aga_enabled=1;
void aga_diag_log(const char *line) { (void)line; }
void _fini(void) {}

void stock_boot(void)
{
    map_memory();
    stock_main();
}
