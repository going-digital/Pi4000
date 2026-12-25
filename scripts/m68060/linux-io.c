/* SPDX-License-Identifier: MPL-2.0
 * Linux console frontend. Devices are explicitly selected.
 * No libasound, SDL or graphics server dependency on the target. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sound/asound.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include "linux-io.h"
#include "host-samples.h"

struct linux_inputs controls;
static struct screen {
    uint8_t *base;
    unsigned w,h,pitch,bpp,red,blue;
} screen;
static int pcm=-1, inputs[3]={-1,-1,-1}, capture;
static uint64_t samples, deadline;
static unsigned frames, underruns;

static void fail(const char *what)
{
    perror(what);
    exit(2);
}

static int device(const char *env,int flags)
{
    const char *name=getenv(env);
    if(!name) return -1;
    int fd=open(name,flags|O_CLOEXEC);
    if(fd<0) fail(name);
    return fd;
}

static void open_screen(int fd)
{
    struct fb_var_screeninfo v;
    struct fb_fix_screeninfo f;
    if(ioctl(fd,FBIOGET_VSCREENINFO,&v)<0 || ioctl(fd,FBIOGET_FSCREENINFO,&f)<0)
        fail("fbdev info");
    unsigned bytes=v.bits_per_pixel/8;
    unsigned bits=bytes==2 ? 5 : 8;
    unsigned high=bytes==2 ? 11 : 16;
    if(v.xres<4 || v.yres<3 || v.xres>16384 || v.yres>16384 ||
       f.type!=FB_TYPE_PACKED_PIXELS || f.visual!=FB_VISUAL_TRUECOLOR ||
       (v.bits_per_pixel!=16 && v.bits_per_pixel!=32) ||
       v.red.length!=bits || v.blue.length!=bits || v.green.length!=(bytes==2?6:8) ||
       v.red.msb_right || v.blue.msb_right || v.green.msb_right ||
       v.green.offset!=bits || !((v.red.offset==high && !v.blue.offset) ||
                                  (v.blue.offset==high && !v.red.offset)) ||
       ((uint64_t)v.xoffset+v.xres)*bytes>f.line_length ||
       ((uint64_t)v.yoffset+v.yres)*f.line_length>f.smem_len) {
        fputs("Unsupported framebuffer layout\n",stderr);
        exit(2);
    }
    uint8_t *base=mmap(NULL,f.smem_len,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(base==MAP_FAILED) fail("fbdev mmap");
    screen=(struct screen){base+(size_t)v.yoffset*f.line_length+v.xoffset*bytes,
                            v.xres,v.yres,f.line_length,bytes,v.red.offset,v.blue.offset};
    for(unsigned y=0;y<screen.h;y++) memset(screen.base+(size_t)y*screen.pitch,0,screen.w*bytes);
}

#include "linux-view.h"

/* Configure a hardware PCM playback node for interleaved 48 kHz S16_LE. */
static void exact(struct snd_pcm_hw_params *p,unsigned id,unsigned value)
{
    if(id<=SNDRV_PCM_HW_PARAM_LAST_MASK) {
        struct snd_mask *m=&p->masks[id-SNDRV_PCM_HW_PARAM_FIRST_MASK];
        memset(m,0,sizeof(*m));
        m->bits[value/32]=1u<<(value%32);
    } else {
        p->intervals[id-SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]=
            (struct snd_interval){.min=value,.max=value,.integer=1};
    }
}

static void pcm_params(struct snd_pcm_hw_params *p)
{
    memset(p,0,sizeof(*p));
    memset(p->masks,0xff,sizeof(p->masks));
    for(unsigned i=0;i<sizeof(p->intervals)/sizeof(*p->intervals);i++)
        p->intervals[i].max=~0u;
    p->rmask=~0u;
    exact(p,SNDRV_PCM_HW_PARAM_ACCESS,SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    exact(p,SNDRV_PCM_HW_PARAM_FORMAT,SNDRV_PCM_FORMAT_S16_LE);
    exact(p,SNDRV_PCM_HW_PARAM_SUBFORMAT,SNDRV_PCM_SUBFORMAT_STD);
    exact(p,SNDRV_PCM_HW_PARAM_RATE,48000);
    exact(p,SNDRV_PCM_HW_PARAM_CHANNELS,2);
    exact(p,SNDRV_PCM_HW_PARAM_PERIOD_SIZE,512);
    exact(p,SNDRV_PCM_HW_PARAM_PERIODS,8);
}

static void open_audio(void)
{
    struct snd_pcm_hw_params p;
    pcm_params(&p);
    if(ioctl(pcm,SNDRV_PCM_IOCTL_HW_PARAMS,&p)<0) fail("PCM hardware parameters");
    struct snd_pcm_sw_params sw={.period_step=1,.avail_min=512,.xfer_align=1,
        .start_threshold=2048,.stop_threshold=4096,.boundary=4096};
    while(sw.boundary<=(INT64_MAX-4096)/2) sw.boundary*=2;
    if(ioctl(pcm,SNDRV_PCM_IOCTL_SW_PARAMS,&sw)<0 ||
       ioctl(pcm,SNDRV_PCM_IOCTL_PREPARE)<0) fail("PCM prepare");
}

static int pcm_command(unsigned long request,void *arg)
{
    return ioctl(pcm,request,arg);
}

static void play(int16_t *buf,unsigned n,int (*command)(unsigned long,void *))
{
    unsigned retries=0;
    while(n) {
        struct snd_xferi x={.buf=buf,.frames=n};
        int rc=command(SNDRV_PCM_IOCTL_WRITEI_FRAMES,&x);
        long result=rc<0 ? -errno : x.result;
        if(result==-EINTR) continue;
        if(result==-EPIPE && !retries++) {
            underruns++;
            if(command(SNDRV_PCM_IOCTL_PREPARE,NULL)<0) fail("PCM recovery");
            continue;
        }
        if(result<=0 || result>n) {
            errno=result<0 ? -result : EIO;
            fail("PCM write");
        }
        buf+=2*result;
        n-=result;
    }
}

static void tone(int16_t *lr,int channel,int block)
{
    int period=channel ? 60 : 120;
    for(int i=0;i<480;i++) {
        int phase=i%period;
        if(phase>period/2) phase=period-phase;
        int gain=block==0 ? i : block==49 ? 479-i : 480;
        lr[2*i+channel]=(phase-period/4)*32*gain/480;
        lr[2*i+1-channel]=0;
    }
}

int linux_audio_test(void)
{
    pcm=device("M68060_PCM",O_WRONLY);
    if(pcm<0) return 2;
    open_audio();
    int16_t lr[960];
    for(int channel=0;channel<2;channel++) {
        for(int block=0;block<50;block++) {
            tone(lr,channel,block);
            play(lr,480,pcm_command);
        }
        memset(lr,0,sizeof lr);
        for(int block=0;block<25;block++) play(lr,480,pcm_command);
    }
    if(ioctl(pcm,SNDRV_PCM_IOCTL_DRAIN)<0) fail("PCM drain");
    printf("48000 Hz stereo, 72000 frames, underruns=%u\n",underruns);
    return underruns ? 1 : 0;
}

enum { KEYBOARD, MOUSE, PAD };
/* Linux evdev codes indexed by physical key position, Amiga raw + 1
 * (zero is unmapped). HOME is deliberately not assumed to be Help. */
static const uint8_t raw[128]={
    [KEY_ESC]=0x46,[KEY_1]=2,3,4,5,6,7,8,9,10,11,12,13,0x42,0x43,
    [KEY_Q]=0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1a,0x1b,0x1c,
    [KEY_ENTER]=0x45,[KEY_LEFTCTRL]=0x64,
    [KEY_A]=0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2b,
    [KEY_GRAVE]=1,[KEY_LEFTSHIFT]=0x61,[KEY_BACKSLASH]=0x0e,
    [KEY_Z]=0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,
    [KEY_RIGHTSHIFT]=0x62,[KEY_KPASTERISK]=0x5e,[KEY_LEFTALT]=0x65,
    [KEY_SPACE]=0x41,[KEY_CAPSLOCK]=0x63,
    [KEY_F1]=0x51,0x52,0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5a,
    [KEY_KP7]=0x3e,0x3f,0x40,0x4b,0x2e,0x2f,0x30,0x5f,0x1e,0x1f,0x20,0x10,0x3d,
    [KEY_102ND]=0x31,[KEY_KPENTER]=0x44,[KEY_KPSLASH]=0x5d,
    [KEY_RIGHTALT]=0x66,[KEY_RIGHTCTRL]=0x64,[KEY_UP]=0x4d,[KEY_DOWN]=0x4e,
    [KEY_LEFT]=0x50,[KEY_RIGHT]=0x4f,[KEY_DELETE]=0x47,[KEY_INSERT]=0x60,
    [KEY_LEFTMETA]=0x67,[KEY_RIGHTMETA]=0x68
};
/* Both USB interfaces advertise Home. Only the typing interface has
 * letters and Page Down (physical HELP). Never depend on event numbering. */
static int builtin,home_down,return_to_host;
static int is_builtin(struct input_id id,int letters,int help)
{
    return id.bustype==BUS_USB && id.vendor==0x1c59 && id.product==0xfe01 && letters && help;
}

static int builtin_fd(int fd)
{
    struct input_id id;
    unsigned char bits[KEY_MAX/8+1]={0};
    if(ioctl(fd,EVIOCGID,&id)<0 || ioctl(fd,EVIOCGBIT(EV_KEY,sizeof bits),bits)<0) return 0;
    return is_builtin(id,bits[KEY_A/8]&(1<<(KEY_A%8)),
                      bits[KEY_PAGEDOWN/8]&(1<<(KEY_PAGEDOWN%8)));
}

static struct input_absinfo limits[2];
static int axis(int axis,int value)
{
    int64_t low=limits[axis].minimum, span=(int64_t)limits[axis].maximum-low;
    if(span<=0) return 0;
    int64_t pos=4*((int64_t)value-low);
    return pos<span ? -1 : pos>3*span ? 1 : 0;
}

static int stock_device(int role,struct input_id id)
{
    return id.bustype==BUS_USB && id.vendor==0x1c59 &&
           ((role==MOUSE && id.product==0x0027) || (role==PAD && id.product==0x0026));
}

static int discover(int role)

{
    char path[48];
    for(int i=0;i<128;i++) {
        snprintf(path,sizeof path,"/dev/input/event%d",i);
        int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
        if(fd<0) continue;
        struct input_id id;
        if(ioctl(fd,EVIOCGID,&id)>=0 &&
           (role==KEYBOARD ? builtin_fd(fd) : stock_device(role,id))) {
            fprintf(stderr,"port %s %s %04x:%04x\n",
                    role==MOUSE?"mouse0":role==PAD?"joy1":"keyboard",path,id.vendor,id.product);
            return fd;
        }
        close(fd);
    }
    fprintf(stderr,"No stock %s detected\n",role==MOUSE?"mouse":role==PAD?"gamepad":"keyboard");
    return -1;
}

static uint8_t fifo[256],down[128],delivered[128],lost[3];
static unsigned head,tail,recoveries,overflows;
static void reconcile(void)
{
    /* Collapse excessive queued transitions to the minimum changes from
     * the state actually delivered. Release stale modifiers first. */
    head=tail=0;
    for(unsigned value=0;value<2;value++)
        for(unsigned k=0;k<128;k++)
            if(down[k]==value && down[k]!=delivered[k])
                fifo[tail++]=k|(value?0:128);
}
static int dx,dy;
static unsigned fires,mouse_events,pad_events;
static uint64_t first_frame;
static const char *bench_dir;
static int screenshot,unpaced;

static int shortcut(unsigned code)
{
    return code>=KEY_F1 && code<=KEY_F9 ? 40+(int)(code-KEY_F1) : 0;
}

static void snapshot(const uint32_t *src)
{
    char path[512];
    if(snprintf(path,sizeof path,"%s/shot.XXXXXX",bench_dir)>=(int)sizeof path) return;
    int fd=mkstemp(path);
    if(fd<0) { perror("snapshot"); return; }
    FILE *f=fdopen(fd,"wb");
    if(!f) { close(fd); unlink(path); return; }
    fprintf(f,"P6\n%d %d\n255\n",AGA_OUT_W,2*AGA_OUT_H);
    unsigned char row[AGA_OUT_W*3];
    for(int y=0;y<AGA_OUT_H;y++) {
        for(int x=0;x<AGA_OUT_W;x++) {
            unsigned rgb=*src++;
            row[3*x]=rgb>>16; row[3*x+1]=rgb>>8; row[3*x+2]=rgb;
        }
        fwrite(row,1,sizeof row,f);
        fwrite(row,1,sizeof row,f);
    }
    int bad=ferror(f);
    if(fclose(f) || bad) { unlink(path); perror("snapshot"); }
    else fprintf(stderr,"PPM snapshot %s frame=%u\n",path,frames);
}
static uint64_t monotonic_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
}
static void progress(void)
{
    if(!first_frame || frames<2) return;
    uint64_t elapsed=monotonic_ns()-first_frame;
    if(elapsed) fprintf(stderr,"frames=%u fps=%.2f mouse_events=%u pad_events=%u\n",
                        frames,1e9*(frames-1)/elapsed,mouse_events,pad_events);
}
#include "linux-worker.h"
#include "linux-display-test.h"
static int speed_key(unsigned k)
{
    return k==KEY_HELP || (builtin && k==KEY_PAGEDOWN);
}
static void mapped_event(int dev,unsigned type,unsigned code,int v)
{
    if(dev==KEYBOARD && type==EV_KEY && v!=2) {
        if(code==KEY_F12 && v) exit(0);
        if(bench_dir && (code==KEY_S || code==KEY_L || code==KEY_T || code==KEY_U)) {
            if(v) exit(code==KEY_S ? 53 : code==KEY_L ? 54 : code==KEY_T ? 55 : 56);
            return;
        }
        if(bench_dir && (code==KEY_4 || code==KEY_8)) {
            if(v) exit(code==KEY_4 ? 51 : 52);
            return;
        }
        if(bench_dir && code==KEY_TAB) { if(v) exit(50); return; }
        if(bench_dir && speed_key(code)) {
            if(v) exit(49);
            return;
        }
        if(bench_dir && code>=KEY_F1 && code<=KEY_F10) {
            if(v && code==KEY_F10) screenshot=1;
            else if(v) exit(shortcut(code));
            return;
        }
        unsigned key=code<sizeof(raw) ? raw[code] : 0;
        if(code==KEY_HELP) key=0x60;
        if(code==KEY_KPLEFTPAREN) key=0x5b;
        if(code==KEY_KPRIGHTPAREN) key=0x5c;
        if(builtin) {
            switch(code) {
            case KEY_HOME:
                if(!v && home_down) return_to_host=1;
                home_down=v!=0;
                return;
            case KEY_PAGEDOWN: key=0x5f+1; break; /* HELP */
            case KEY_F11: key=0x0d+1; break;      /* left of Backspace */
            case KEY_BACKSLASH: key=0x2b+1; break; /* ISO by Return */
            case KEY_F14: key=0x5a+1; break;
            case KEY_F15: key=0x5b+1; break;
            }
        }
        if(!key) return;
        assert(key<=128);
        down[key-1]=!!v;
        if(tail-head==sizeof fifo) {
            overflows++;
            reconcile();
        } else fifo[tail++%sizeof(fifo)]=(key-1)|(v?0:128);
    } else if(dev==MOUSE) {
        if(type==EV_REL || type==EV_KEY) mouse_events++;
        if(type==EV_REL && code==REL_X) controls.x+=(unsigned)v;
        if(type==EV_REL && code==REL_Y) controls.y+=(unsigned)v;
        if(type==EV_KEY && (code==BTN_LEFT || code==BTN_RIGHT)) {
            unsigned bit=code==BTN_LEFT ? 1 : 2;
            controls.buttons=(controls.buttons&~bit)|(v?bit:0);
        }
    } else if(dev==PAD) {
        if(type==EV_ABS || type==EV_KEY) pad_events++;
        if(type==EV_ABS && code==ABS_X) dx=axis(0,v);
        if(type==EV_ABS && code==ABS_Y) dy=axis(1,v);
        if(type==EV_ABS && code==ABS_HAT0X) dx=v;
        if(type==EV_ABS && code==ABS_HAT0Y) dy=v;
        if(type==EV_KEY) {
            unsigned mask=code==BTN_SOUTH ? 1 : code==BTN_TRIGGER ? 2 :
                          code==BTN_THUMB ? 4 : code==BTN_THUMB2 ? 8 : code==BTN_TOP ? 16 : 0;
            fires=(fires & ~mask) | (v ? mask : 0);
            controls.fire=!!fires;
            if(code==BTN_DPAD_UP) dy=v?-1:0;
            if(code==BTN_DPAD_DOWN) dy=v?1:0;
            if(code==BTN_DPAD_LEFT) dx=v?-1:0;
            if(code==BTN_DPAD_RIGHT) dx=v?1:0;
        }
        controls.joy=(dx<0?0x300:0) ^ (dx>0?3:0) ^ (dy<0?0x100:0) ^ (dy>0?1:0);
    }
}

static void restore_input(int dev,const unsigned char *keys)
{
    if(dev==KEYBOARD) {
        memset(down,0,sizeof down);
        head=tail=home_down=0;
    } else if(dev==MOUSE) {
        controls.buttons=0; /* Lost relative deltas cannot be reconstructed. */
    } else {
        dx=dy=fires=controls.fire=controls.joy=0;
        const unsigned axes[]={ABS_X,ABS_Y,ABS_HAT0X,ABS_HAT0Y};
        for(unsigned i=0;i<4;i++) {
            struct input_absinfo info;
            if(ioctl(inputs[dev],EVIOCGABS(axes[i]),&info)==0 && (i<2 || info.value))
                mapped_event(dev,EV_ABS,axes[i],info.value);
        }
    }
    for(unsigned k=0;k<=KEY_MAX;k++) {
        if(!(keys[k/8]&(1u<<(k%8)))) continue;
        if(dev==KEYBOARD && (k==KEY_F12 || k==KEY_HOME ||
            (bench_dir && (k==KEY_S || k==KEY_L || k==KEY_T || k==KEY_U || k==KEY_4 || k==KEY_8 || k==KEY_TAB || speed_key(k) || (k>=KEY_F1 && k<=KEY_F10))))) continue;
        mapped_event(dev,EV_KEY,k,1);
    }
    if(dev==KEYBOARD) reconcile();
    lost[dev]=0;
    recoveries++;
}

static void event(int dev,unsigned type,unsigned code,int v)
{
    if(type==EV_SYN && code==SYN_DROPPED) lost[dev]=1;
    if(!lost[dev]) {
        mapped_event(dev,type,code,v);
        return;
    }
    if(type!=EV_SYN || code!=SYN_REPORT) return;
    unsigned char keys[KEY_MAX/8+1]={0};
    if(ioctl(inputs[dev],EVIOCGKEY(sizeof keys),keys)<0)
        fprintf(stderr,"Input %d snapshot unavailable, releasing buttons\n",dev);
    restore_input(dev,keys);
    fprintf(stderr,"Input %d resynchronised, total=%u\n",dev,recoveries);
}

static int next_key(int ready)
{
    if(!ready || head==tail) return -1;
    unsigned k=fifo[head++%sizeof fifo];
    delivered[k&127]=!(k&128);
    return k;
}

void linux_start(void)
{
    if(!parse_view(&view,getenv("M68060_SCALE"),getenv("M68060_VIEW"))) {
        fputs("Invalid display settings\n",stderr);
        exit(2);
    }
    bench_dir=getenv("M68060_BENCH_DIR");
    unpaced=getenv("M68060_UNPACED")!=NULL;
    const char *mode=getenv("M68060_DISPLAY");
    int fb=mode && !strcmp(mode,"off") ? -1 : device("M68060_FB",O_RDWR);
    if(fb>=0) { open_screen(fb); close(fb); }
    capture=getenv("M68060_CAPTURE")!=NULL;
    if(capture) {
        if(screen.base) exit(2);
        screen=(struct screen){calloc(AGA_OUT_W*AGA_OUT_H,4),AGA_OUT_W,AGA_OUT_H,
                               AGA_OUT_W*4,4,16,0};
        if(!screen.base) fail("capture");
    }
    display_start();
    pcm=device("M68060_PCM",O_WRONLY);
    if(pcm>=0) open_audio();
    const char *names[]={"M68060_KBD","M68060_MOUSE","M68060_PAD"};
    for(int i=0;i<3;i++) {
        const char *name=getenv(names[i]);
        if(name && !strcmp(name,"auto")) inputs[i]=discover(i);
        else inputs[i]=device(names[i],O_RDONLY|O_NONBLOCK);
        if(i==KEYBOARD && inputs[i]>=0 && builtin_fd(inputs[i])) {
            /* Keep guest keystrokes out of the calling terminal. Closing the
             * descriptor on exit releases the grab, including on errors. */
            if(ioctl(inputs[i],EVIOCGRAB,1)<0) fail("THEA1200 keyboard grab");
            builtin=1;
        }
        if(i==PAD && inputs[i]>=0) {
            for(int j=0;j<2;j++) {
                if(ioctl(inputs[i],EVIOCGABS(j),&limits[j])==0)
                    event(PAD,EV_ABS,j,limits[j].value);
            }
            pad_events=0;
        }
        int version;
        if(inputs[i]>=0 && ioctl(inputs[i],EVIOCGVERSION,&version)<0) fail("evdev");
    }
    if(screen.base && !capture && getenv("M68060_REQUIRE_EXIT") && inputs[KEYBOARD]<0)
        exit(2);
    if(screen.base && !capture) atexit(progress);
    controls.mouse=inputs[MOUSE]>=0;
    controls.pad=inputs[PAD]>=0;
}

const uint32_t *linux_capture(void)
{
    return capture ? (const uint32_t *)screen.base : NULL;
}

int linux_frame(aga_t *aga,int ready)
{
    for(int i=0;i<3;i++) if(inputs[i]>=0) for(int batch=0;batch<8;batch++) {
        struct input_event events[64];
        ssize_t n=read(inputs[i],events,sizeof(events));
        if(n<0 && errno==EAGAIN) break;
        if(n<0 && errno==EINTR) continue;
        if(n<=0 || n%sizeof(*events)) { if(!n) errno=ENODEV; fail("input read"); }
        for(unsigned j=0;j<n/sizeof(*events);j++)
            event(i,events[j].type,events[j].code,events[j].value);
    }
    if(return_to_host) exit(0);
    if(screenshot) { snapshot(aga_framebuffer(aga)); screenshot=0; }
    if(screen.base) {
        sample_area=DISPLAY;
        submit(aga_framebuffer(aga));
        sample_area=FRONTEND;
    }
    int16_t lr[2048];
    int n;
    while((n=aga_audio_pull(aga,lr,1024,48000))>0) {
        samples+=n;
        if(pcm>=0) play(lr,n,pcm_command);
    }
    frames++;
    if(screen.base && !capture && frames==1) first_frame=monotonic_ns();
    if(first_frame && !(frames%500)) progress();
    if(screen.base && !capture && pcm<0 && !unpaced) {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC,&t);
        uint64_t now=(uint64_t)t.tv_sec*1000000000+t.tv_nsec;
        if(now>deadline+100000000) deadline=now;
        deadline+=20000000;
        t=(struct timespec){deadline/1000000000,deadline%1000000000};
        while(clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&t,NULL)==EINTR) {}
        pacing_ns+=monotonic_ns()-now;
    }
    return next_key(ready);
}

void linux_stats(unsigned fast,unsigned jit)
{
    struct rusage usage;
    if(getrusage(RUSAGE_SELF,&usage)) fail("getrusage");
    fprintf(stderr,"Linux frames=%u samples=%" PRIu64 " underruns=%u fastMiB=%u jitMiB=%u peakKiB=%ld\n",
            frames,samples,underruns,fast>>20,jit>>20,usage.ru_maxrss);
}

static int16_t silent[16];
static int stage;
static int fake_pcm(unsigned long request,void *data)
{
    struct snd_xferi *x=data;
    unsigned step=stage++;
    if(step==2) {
        assert(request==SNDRV_PCM_IOCTL_PREPARE && !data);
        return 0;
    }
    assert(request==SNDRV_PCM_IOCTL_WRITEI_FRAMES && step<5);
    assert(x->buf==silent+(step==4?6:0) && x->frames==(step==4?5:8));
    if(step==0) { errno=EINTR; return -1; }
    x->result=step==1 ? -EPIPE : step==3 ? 3 : 5;
    return 0;
}

static void keyboard_test(void)
{
    static const struct { unsigned code,symbol; int expected; } cases[]={
#include "keyboard-fixtures.inc"
    };
    struct input_id id={.bustype=BUS_USB,.vendor=0x1c59,.product=0xfe01};
    assert(is_builtin(id,1,1) && !is_builtin(id,0,0));
    id.product++;
    assert(!is_builtin(id,1,1));
    builtin=1;
    event(KEYBOARD,EV_KEY,KEY_HOME,0);
    assert(!return_to_host);
    for(unsigned i=0;i<sizeof cases/sizeof cases[0];i++) {
        unsigned code=cases[i].code;
        int rawcode=cases[i].expected;
        assert(cases[i].symbol==code);
        event(KEYBOARD,EV_KEY,code,1);
        event(KEYBOARD,EV_KEY,code,2);
        assert(!return_to_host && next_key(0)==-1);
        event(KEYBOARD,EV_KEY,code,0);
        if(rawcode<0) {
            assert(return_to_host && !home_down);
            return_to_host=0;
        } else {
            assert(!return_to_host && next_key(1)==rawcode);
            assert(next_key(1)==(rawcode|128));
        }
        assert(next_key(1)==-1);
    }
    builtin=0;
    event(KEYBOARD,EV_KEY,KEY_HOME,1);
    event(KEYBOARD,EV_KEY,KEY_HOME,0);
    event(KEYBOARD,EV_KEY,KEY_F11,1);
    event(KEYBOARD,EV_KEY,KEY_PAGEDOWN,1);
    event(KEYBOARD,EV_KEY,KEY_BACKSLASH,1);
    assert(!return_to_host && next_key(1)==0x0d && next_key(1)==-1);
    puts("THEA1200 keyboard: 97 press/repeat/release cases passed");
}

void linux_io_test(void)
{
    display_test();
    keyboard_test();
    /* The final F11 press in the fixture has reached the guest. */
    unsigned char keys[KEY_MAX/8+1]={0};
    keys[KEY_A/8]|=1u<<(KEY_A%8);
    keys[KEY_F12/8]|=1u<<(KEY_F12%8);
    event(KEYBOARD,EV_SYN,SYN_DROPPED,0);
    event(KEYBOARD,EV_KEY,KEY_F12,1);
    restore_input(KEYBOARD,keys);
    assert(next_key(1)==0x8d && next_key(1)==0x20 && next_key(1)==-1);
    for(int i=0;i<300;i++) event(KEYBOARD,EV_KEY,KEY_A,i&1);
    event(KEYBOARD,EV_KEY,KEY_A,0);
    while(next_key(1)>=0) {}
    assert(overflows && !delivered[0x20]);
    event(MOUSE,EV_KEY,BTN_LEFT,1);
    event(MOUSE,EV_SYN,SYN_DROPPED,0);
    event(MOUSE,EV_REL,REL_X,80);
    event(MOUSE,EV_SYN,SYN_REPORT,0);
    assert(!controls.buttons && !controls.x && !lost[MOUSE]);
    event(PAD,EV_KEY,BTN_SOUTH,1);
    event(PAD,EV_KEY,BTN_DPAD_DOWN,1);
    event(PAD,EV_SYN,SYN_DROPPED,0);
    event(PAD,EV_SYN,SYN_REPORT,0);
    assert(!controls.joy && !controls.fire && recoveries==3);
    puts("evdev recovery and queue overflow passed");
    int16_t lr[960];
    for(int side=0;side<2;side++) {
        tone(lr,side,1);
        assert(lr[side]<0);
        for(int i=0;i<480;i++) assert(!lr[2*i+1-side]);
    }
    play(silent,8,fake_pcm);
    assert(stage==5 && underruns==1);
    static uint32_t src[AGA_OUT_W*AGA_OUT_H];
    src[0]=0xff4000;
    uint16_t fb[3][6];
    memset(fb,0xa5,sizeof(fb));
    present((struct screen){(uint8_t *)fb,4,3,sizeof(fb[0]),2,11,0},src,0);
    assert(fb[0][0]==0xfa00 && fb[0][4]==0xa5a5 && fb[2][3]==0);
    uint32_t out[3][6]={0};
    present((struct screen){(uint8_t *)out,6,3,sizeof(out[0]),4,0,16},src,0);
    assert(out[0][1]==0xff0040ff && !out[0][0] && !out[2][5]);
    assert(!parse_view(&view,"bogus",NULL));
    assert(!parse_view(&view,"aspect","400,0,0,0"));
    assert(!parse_view(&view,"sharp","0,0,0,0x"));
    assert(blend(0xffffff,0,128)==0x7f7f7f);
    src[(AGA_OUT_H-1)*AGA_OUT_W+399]=0x010203;
    for(int i=0;i<4;i++) {
        const char *modes[]={"integer","pixel","sharp","stretch"};
        assert(parse_view(&view,modes[i],"399,285,1,0"));
        memset(out,0,sizeof out);
        present((struct screen){(uint8_t *)out,6,3,sizeof(out[0]),4,16,0},src,0);
        assert(!out[0][0] && out[0][3]==0xff010203);
    }
    view=(struct view){0};
    struct snd_pcm_hw_params p;
    pcm_params(&p);
    assert(p.intervals[SNDRV_PCM_HW_PARAM_RATE-SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min==48000);
    assert(p.intervals[SNDRV_PCM_HW_PARAM_CHANNELS-SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].max==2);
    event(KEYBOARD,EV_KEY,KEY_A,1);
    event(KEYBOARD,EV_KEY,KEY_A,2);
    event(KEYBOARD,EV_KEY,KEY_A,0);
    assert(next_key(0)==-1 && next_key(1)==0x20 && next_key(1)==0xa0 && next_key(1)==-1);
    event(MOUSE,EV_REL,REL_X,-1);
    event(MOUSE,EV_REL,REL_Y,260);
    event(MOUSE,EV_KEY,BTN_LEFT,1);
    event(MOUSE,EV_KEY,BTN_RIGHT,1);
    event(MOUSE,EV_KEY,BTN_LEFT,0);
    assert(controls.x==255 && controls.y==4 && controls.buttons==2);
    assert(shortcut(KEY_F1)==40 && shortcut(KEY_F9)==48 && !shortcut(KEY_F10));
    struct input_id stock={.bustype=BUS_USB,.vendor=0x1c59,.product=0x26};
    assert(stock_device(PAD,stock) && !stock_device(MOUSE,stock));
    stock.product=0x27;
    assert(stock_device(MOUSE,stock) && !stock_device(PAD,stock));
    limits[0].maximum=limits[1].maximum=255;
    event(PAD,EV_ABS,ABS_X,0);
    event(PAD,EV_ABS,ABS_Y,255);
    assert(controls.joy==0x301);
    event(PAD,EV_ABS,ABS_X,127);
    event(PAD,EV_ABS,ABS_Y,128);
    assert(!controls.joy);
    event(PAD,EV_KEY,BTN_TRIGGER,1);
    event(PAD,EV_KEY,BTN_THUMB,1);
    event(PAD,EV_KEY,BTN_TRIGGER,0);
    assert(controls.fire);
    event(PAD,EV_KEY,BTN_THUMB,0);
    assert(!controls.fire);
    event(PAD,EV_ABS,ABS_HAT0X,-1);
    event(PAD,EV_ABS,ABS_HAT0Y,-1);
    event(PAD,EV_KEY,BTN_SOUTH,1);
    assert(controls.joy==0x200 && controls.fire);
    event(PAD,EV_ABS,ABS_HAT0X,1);
    event(PAD,EV_ABS,ABS_HAT0Y,0);
    event(PAD,EV_KEY,BTN_SOUTH,0);
    assert(controls.joy==3 && !controls.fire);
    /* Hand a known state to the guest bus regression. */
    controls.mouse=controls.pad=1;
    event(MOUSE,EV_KEY,BTN_LEFT,1);
    event(PAD,EV_KEY,BTN_SOUTH,1);
    event(KEYBOARD,EV_KEY,KEY_A,1);
    event(KEYBOARD,EV_KEY,KEY_A,0);
}
