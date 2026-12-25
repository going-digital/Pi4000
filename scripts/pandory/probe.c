// SPDX-License-Identifier: MPL-2.0
// Explicit, single-key foreground trials. No background mode, text or timestamps.
#include <errno.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int node(const char *prefix,int i)
{
    char path[80];
    snprintf(path,sizeof path,"/dev/%s%d",prefix,i);
    return open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
}
static long long now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC,&t);
    return (long long)t.tv_sec*1000+t.tv_nsec/1000000;
}
static void hex(const unsigned char *p,int n)
{
    for(int i=0;i<n;i++) printf("%02x",p[i]);
}
static int bit(unsigned char *bits,int b) { return !!(bits[b/8]&(1u<<(b%8))); }
static void list(void)
{
    for(int i=0;i<128;i++) {
        int fd=node("input/event",i);
        if(fd<0) continue;
        unsigned char keys[KEY_MAX/8+1]={0};
        struct input_id id={0};
        char name[128]={0};
        ioctl(fd,EVIOCGNAME(sizeof name-1),name);
        ioctl(fd,EVIOCGID,&id);
        ioctl(fd,EVIOCGBIT(EV_KEY,sizeof keys),keys);
        printf("event%d %04x:%04x:%04x %s%s%s%s%s\n",i,id.bustype,id.vendor,id.product,
               bit(keys,KEY_A)?"keyboard ":"",bit(keys,BTN_LEFT)?"mouse ":"",
               bit(keys,KEY_HOME)||bit(keys,KEY_HOMEPAGE)?"home ":"",
               bit(keys,BTN_SOUTH)?"pad ":"",name);
        close(fd);
    }
    for(int i=0;i<128;i++) {
        int fd=node("hidraw",i);
        if(fd<0) continue;
        struct hidraw_devinfo h={0};
        struct hidraw_report_descriptor d={0};
        int size=0;
        ioctl(fd,HIDIOCGRAWINFO,&h);
        printf("hidraw%d %04x:%04x:%04x descriptor=",i,h.bustype,
               (unsigned short)h.vendor,(unsigned short)h.product);
        if(ioctl(fd,HIDIOCGRDESCSIZE,&size)>=0 && size>0 && size<=(int)sizeof d.value) {
            d.size=size;
            if(ioctl(fd,HIDIOCGRDESC,&d)>=0 && d.size<=sizeof d.value) hex(d.value,d.size);
        }
        puts("");
        close(fd);
    }
}

struct trial { unsigned scan,key; int has_scan,down,up; };
static int sample(struct trial *t,struct input_event e)
{
    if(e.type==EV_SYN && e.code==SYN_DROPPED) return -1;
    if(e.type==EV_MSC && e.code==MSC_SCAN && !t->down) {
        t->scan=e.value;
        t->has_scan=1;
    }
    if(e.type==EV_SYN && !t->down) t->has_scan=0;
    if(e.type!=EV_KEY || e.value==2) return 0;
    if(e.value==1 && !t->down) { t->down=1; t->key=e.code; }
    else if(t->down && !t->up && e.code==t->key && !e.value) t->up=1;
    else return -1;
    return 0;
}

static void flush(void) { tcflush(0,TCIFLUSH); }
static int keyboard(int fd,int index,struct input_id id)
{
    if(!isatty(0) || tcgetpgrp(0)!=getpgrp()) {
        fputs("Run from the foreground terminal.\n",stderr); return 2;
    }
    // Wait for the arming Return to come up before opening raw interfaces.
    unsigned char held[KEY_MAX/8+1];
    for(int i=0;;i++) {
        if(i==200 || ioctl(fd,EVIOCGKEY(sizeof held),held)<0) return 3;
        if(!bit(held,KEY_ENTER) && !bit(held,KEY_KPENTER)) break;
        usleep(10000);
    }
    struct input_event stale[16];
    for(int i=0;i<16 && read(fd,stale,sizeof stale)>0;i++) {}
    atexit(flush);
    struct pollfd p[129]={{fd,POLLIN,0}};
    int raw[129]={0}, count=1;
    for(int i=0;i<128;i++) {
        int f=node("hidraw",i);
        if(f<0) continue;
        struct hidraw_devinfo h;
        if(ioctl(f,HIDIOCGRAWINFO,&h)<0 || h.bustype!=id.bustype ||
           (unsigned short)h.vendor!=id.vendor || (unsigned short)h.product!=id.product) {
            close(f); continue;
        }
        raw[count]=i;
        p[count++]=(struct pollfd){f,POLLIN,0};
    }
    struct trial t={0};
    int source=0,n[2]={0},reports=0;
    unsigned char packet[2][256];
    long long end=now()+6000;
    fprintf(stderr,"Tap the indicated key once now.\n");
    while(now()<end && tcgetpgrp(0)==getpgrp()) {
        if(poll(p,count,25)<0) return 3;
        if(p[0].revents&(POLLHUP|POLLERR|POLLNVAL)) return 3;
        if(p[0].revents&POLLIN) {
            struct input_event events[16];
            ssize_t r=read(fd,events,sizeof events);
            if(r<=0 || r%sizeof(*events)) return 3;
            for(unsigned j=0;j<r/sizeof(*events);j++) {
                int completed=t.up;
                if(sample(&t,events[j])) return 3;
                if(!completed && t.up) end=now()+100;
            }
        }
        for(int j=1;j<count;j++) if(p[j].revents&POLLIN) {
            unsigned char buf[256];
            int len=read(p[j].fd,buf,sizeof buf);
            if(len<=0 || len>=256 || (source && source!=j)) return 3;
            if(reports && n[reports-1]==len && !memcmp(packet[reports-1],buf,len)) continue;
            if(reports==2) return 3;
            source=j;
            n[reports]=len;
            memcpy(packet[reports++],buf,len);
            if(reports==2 && !t.down) end=now()+150;
        }
    }
    if(!t.up && (t.down || reports!=2)) return 4;
    printf("event%d,%04x,%04x,%04x,",index,id.bustype,id.vendor,id.product);
    if(t.up) printf("%u",t.key);
    putchar(',');
    if(t.has_scan) printf("%08x",t.scan);
    putchar(',');
    if(t.has_scan && t.scan>>16 && id.bustype==BUS_USB)
        printf("%04x:%04x",t.scan>>16,t.scan&65535);
    putchar(',');
    if(source) printf("hidraw%d",raw[source]);
    putchar(',');
    if(reports==2) hex(packet[0],n[0]);
    putchar(',');
    if(reports==2) hex(packet[1],n[1]);
    puts("");
    return 0;
}

static int mouse(int fd)
{
    long long end=now()+8000;
    int dx=0,dy=0,up=0,down=0,press=0,release=0;
    while(now()<end) {
        struct pollfd p={fd,POLLIN,0};
        if(poll(&p,1,100)<0) return 3;
        if(!p.revents) continue;
        struct input_event e;
        if(read(fd,&e,sizeof e)!=sizeof e) return 3;
        if(e.type==EV_REL) {
            if(e.code==REL_X) dx+=abs(e.value);
            if(e.code==REL_Y) dy+=abs(e.value);
            if(e.code==REL_WHEEL) { up+=e.value>0; down+=e.value<0; }
        }
        if(e.type==EV_KEY && e.code>=BTN_LEFT && e.code<=BTN_MIDDLE) {
            int b=1<<(e.code-BTN_LEFT);
            if(e.value) press|=b; else release|=b;
        }
    }
    printf("x_travel=%d y_travel=%d left=%d right=%d middle=%d wheel_up=%d wheel_down=%d\n",
           dx,dy,!!(press&release&1),!!(press&release&2),!!(press&release&4),up,down);
    return dx && dy && (press&release&3)==3 ? 0 : 4;
}

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"selftest")) {
        struct trial t={0};
        struct input_event e={.type=EV_MSC,.code=MSC_SCAN,.value=0x70004};
        if(sample(&t,e)) return 1;
        e=(struct input_event){.type=EV_KEY,.code=KEY_A,.value=1};
        if(sample(&t,e) || !t.has_scan || t.scan!=0x70004 || t.key!=KEY_A) return 1;
        e.value=2;
        if(sample(&t,e) || t.up) return 1;
        e.value=0;
        if(sample(&t,e) || !t.up) return 1;
        e.value=1;
        if(!sample(&t,e)) return 1;
        t=(struct trial){0};
        e.code=KEY_HOMEPAGE;
        if(sample(&t,e) || t.has_scan || t.key!=KEY_HOMEPAGE) return 1;
        e=(struct input_event){.type=EV_SYN,.code=SYN_DROPPED};
        if(!sample(&t,e)) return 1;
        puts("Single-key tests passed");
        return 0;
    }
    if(argc==2 && !strcmp(argv[1],"list")) { list(); return 0; }
    if(argc!=3 || !*argv[2] || strlen(argv[2])>3 ||
       strspn(argv[2],"0123456789")!=strlen(argv[2])) return 2;
    int i=atoi(argv[2]),fd=node("input/event",i);
    struct input_id id;
    if(fd<0 || ioctl(fd,EVIOCGID,&id)<0) {perror("evdev");return 2;}
    if(!strcmp(argv[1],"key")) return keyboard(fd,i,id);
    if(!strcmp(argv[1],"mouse")) return mouse(fd);
    return 2;
}
