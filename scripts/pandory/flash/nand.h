// SPDX-License-Identifier: MPL-2.0
// Included only by image.c. Raw boot requests are opt-in, specific to this build.
#include <sys/klog.h>
#include <sys/utsname.h>
#include <stddef.h>

static const char *srcid="CBA5087C53286D2DF29E335";
static const unsigned char note[]={
    4,0,0,0,20,0,0,0,3,0,0,0,'G','N','U',0,
    0x32,0xf8,0x67,0x30,0x8e,0xdd,0x10,0x88,0x8d,0xb3,
    0xc3,0x6a,0x49,0x2a,0x62,0xf0,0xa1,0x5a,0x7c,0x49
};

static void nand_log(void)
{
    // SYSLOG_ACTION_READ_ALL reads the ring without consuming or clearing it.
    int cap=klogctl(10,NULL,0);
    if(cap<1 || cap>16*1024*1024) cap=1024*1024;
    char *text=malloc(cap+1);
    if(!text) fail("log buffer");
    int len=klogctl(3,text,cap);
    if(len<0) message("Kernel log unavailable: %s\n",strerror(errno));
    else {
        text[len]=0;
        const char *tags[]={"nand","[ND]","[NE]","uboot","u-boot","boot0","boot1",
            "mbr_block","partition","chip_cnt","chip_id","id_number:","blk_cnt_per",
            "sector_cnt_per","page_cnt_per","logic_start_block","ecc_mode","channel 0 chip",
            "channel 1 chip","bad block","physic_info","sunxi_mbr","toc1"};
        for(char *line=strtok(text,"\n");line;line=strtok(NULL,"\n")) {
            for(unsigned i=0;i<sizeof tags/sizeof *tags;i++) if(strcasestr(line,tags[i])) {
                fprintf(logfile,"kernel %s\n",line);
                break;
            }
        }
    }
    free(text);
}

// Only record NAND/partition descriptions, never the whole live tree.
static void describe_tree(const char *path,int inside,int depth)
{
    if(depth>12 || strlen(path)>700) return;
    DIR *d=opendir(path);
    if(!d) return;
    struct dirent *e;
    while((e=readdir(d))) {
        if(e->d_name[0]=='.') continue;
        char sub[1024];
        snprintf(sub,sizeof sub,"%s/%s",path,e->d_name);
        struct stat st;
        if(lstat(sub,&st)) continue;
        if(S_ISDIR(st.st_mode)) {
            describe_tree(sub,inside || strcasestr(e->d_name,"nand") ||
                          !strncmp(e->d_name,"partition",9),depth+1);
        } else if(inside && S_ISREG(st.st_mode)) {
            const char *attr=e->d_name;
            if(strcmp(attr,"reg") && strcmp(attr,"label") && strcmp(attr,"compatible") &&
               strcmp(attr,"status") && strcmp(attr,"name") && strcmp(attr,"read-only") &&
               strcmp(attr,"#address-cells") && strcmp(attr,"#size-cells") &&
               !strstr(attr,"ecc-") && !strstr(attr,"page-size")) continue;
            int fd=open(sub,O_RDONLY|O_NOFOLLOW);
            if(fd<0) continue;
            unsigned char bytes[256];
            ssize_t n=read(fd,bytes,sizeof bytes);
            close(fd);
            if(n<0) continue;
            fprintf(logfile,"DT %s=",sub);
            for(ssize_t i=0;i<n;i++) fprintf(logfile,"%02x",bytes[i]);
            fprintf(logfile,"\n");
        }
    }
    closedir(d);
}

static void geometry(void)
{
    char buf[256],base[512];
    const char *attrs[]={"dev","size","start","ro","partition","alignment_offset",
        "queue/logical_block_size","queue/physical_block_size","queue/minimum_io_size",
        "queue/optimal_io_size","device/model","device/vendor","type","name","offset",
        "erasesize","writesize","oobsize","bad_blocks","ecc_strength","ecc_step_size"};
    const char *dirs[]={"/sys/class/block","/sys/class/mtd"};
    for(int i=0;i<2;i++) {
        DIR *d=opendir(dirs[i]);
        if(!d) continue;
        struct dirent *e;
        while((e=readdir(d))) {
            const char *n=e->d_name;
            if(strncmp(n,"nand",4) && strncmp(n,"mtd",3)) continue;
            snprintf(base,sizeof base,"%s/%s",dirs[i],n);
            for(unsigned j=0;j<sizeof attrs/sizeof *attrs;j++)
                if(field(base,attrs[j],buf,sizeof buf))
                    fprintf(logfile,"%s/%s=%s\n",base,attrs[j],buf);
        }
        closedir(d);
    }
    inventory("/proc/version");
    if(field("/sys/module/nand","srcversion",buf,sizeof buf))
        message("nand srcversion %s\n",buf);
    FILE *modules=fopen("/proc/modules","r");
    if(modules) {
        while(fgets(buf,sizeof buf,modules))
            if(!strncmp(buf,"nand ",5)) fprintf(logfile,"module %.60s\n",buf);
        fclose(modules);
    }
    describe_tree(access("/sys/firmware/devicetree/base",R_OK)==0 ?
                  "/sys/firmware/devicetree/base":"/proc/device-tree",0,0);
    nand_log();
    if(fflush(logfile) || fsync(fileno(logfile))) fail("survey flush");
}

static int identity(void)
{
    struct utsname u;
    char src[128];
    if(uname(&u) || strcmp(u.release,"3.10.65") || strcmp(u.machine,"aarch64")) return 0;
    int have=field("/sys/module/nand","srcversion",src,sizeof src);
    if(have && strcmp(src,srcid)) return 0;
    unsigned char data[sizeof note+1];
    int fd=open("/sys/module/nand/notes/.note.gnu.build-id",O_RDONLY|O_NOFOLLOW);
    if(fd<0) {
        message("No live GNU build ID available.\n");
        return 0;
    }
    ssize_t n=read(fd,data,sizeof data);
    close(fd);
    return n==sizeof note && !memcmp(data,note,sizeof note);
}

static uint32_t word(const unsigned char *b)
{
    uint32_t x;
    memcpy(&x,b,4);
    return x;
}

enum { HEADER_READ=32768, BOOT_MAX=8*1024*1024 };
struct request { void *buffer; uint32_t length,padding; };
_Static_assert(sizeof(struct request)==16 && offsetof(struct request,length)==8,"native ARM64 ABI");

static int boot_read(int fd,int stage,void *dst,unsigned size)
{
    struct request r={dst,size,0};
    if(size<HEADER_READ || size>BOOT_MAX || size%HEADER_READ) return -1;
    // No generic command argument and no write, erase or repair requests.
    if(stage==0) return ioctl(fd,0x767dUL,&r);
    if(stage==1) return ioctl(fd,0x767eUL,&r);
    return -1;
}

static unsigned header(const unsigned char *b,int stage,unsigned *sumoff)
{
    unsigned len;
    if(!memcmp(b+4,stage?"eGON.BT1":"eGON.BT0",8)) {
        *sumoff=12;
        len=word(b+(stage?20:16));
    } else if(stage && word(b+16)==0x89119800) {
        *sumoff=20;
        len=word(b+36);
    } else if(!stage && !memcmp(b,"TOC0.GLH",8) && word(b+8)==0x89119800) {
        *sumoff=12;
        len=word(b+28);
    } else return 0;
    if(len<512 || len%4 || len>(stage?BOOT_MAX:HEADER_READ)) return 0;
    return len;
}

static int capture(int fd,int stage,int (*reader)(int,int,void *,unsigned))
{
    unsigned char *a=malloc(BOOT_MAX),*b=malloc(BOOT_MAX);
    if(!a || !b) fail("boot buffers");
    unsigned offset=0,len=0;
    const char *err="header read rejected";
    memset(a,0,HEADER_READ);
    if(reader(fd,stage,a,HEADER_READ)) goto done;
    len=header(a,stage,&offset);
    err="unknown signature or invalid declared length";
    if(!len) goto done;
    unsigned rounded=(len+HEADER_READ-1)&~(HEADER_READ-1);
    if(rounded>HEADER_READ) {
        memset(b,0,rounded);
        err="full read or header comparison failed";
        if(reader(fd,stage,b,rounded) || memcmp(a,b,HEADER_READ)) goto done;
        memcpy(a,b,len);
    }
    memset(b,0xff,rounded);
    err="second read failed or changed";
    if(reader(fd,stage,b,rounded) || memcmp(a,b,len)) goto done;
    uint32_t sum=0;
    for(unsigned i=0;i<len;i+=4) sum+=i==offset?0x5f0a6c39:word(a+i);
    err="additive checksum mismatch";
    if(sum!=word(a+offset)) goto done;
    const char *name=stage?"Boot1.bin":"Boot0.bin";
    FILE *f=output(name);
    if(fwrite(a,1,len,f)!=len) fail(name);
    finish(f);
    unsigned char h[32],t[32];
    sha_start(); sha_feed(a,len); sha_finish(h);
    int in=open(name,O_RDONLY|O_NOFOLLOW);
    if(in<0) fail(name);
    posix_fadvise(in,0,0,POSIX_FADV_DONTNEED);
    transfer(in,-1,len,t);
    close(in);
    if(memcmp(h,t,sizeof h)) fail("USB boot file comparison");
    for(int j=0;j<32;j++) fprintf(sums,"%02x",h[j]);
    fprintf(sums,"  %s\n",name);
    message("%s %u bytes. Two matching reads and checksum OK.\n",name,len);
    err=NULL;
done:
    if(err) message("Boot%d unavailable: %s. No image accepted.\n",stage,err);
    free(a); free(b);
    return !err;
}

static int survey(int boot)
{
    geometry();
    int match=identity();
    message("Audited NAND driver identity: %s\n",match?"match":"unconfirmed");
    int ok=0;
    if(boot && match) {
        struct source *a=NULL,*b=NULL;
        for(unsigned i=0;i<count;i++) {
            if(!strcmp(sources[i].name,"nanda")) a=&sources[i];
            if(!strcmp(sources[i].name,"nandb")) b=&sources[i];
        }
        struct stat sa,sb;
        if(a && b && count==2 && a->bytes==16*MIB && b->bytes==427*MIB &&
           !fstat(a->fd,&sa) && !fstat(b->fd,&sb) &&
           sa.st_rdev==makedev(93,0) && sb.st_rdev==makedev(93,16)) {
            unsigned char h[32];
            static const unsigned char expected[32]={
                0x18,0xd5,0x70,0x5c,0xc4,0x6b,0xdd,0x8f,0x8b,0x60,0x3b,0xcb,0xc0,0x1e,0x26,0x9e,
                0x88,0x3a,0x73,0x04,0xbb,0xe9,0x0c,0xe6,0xc7,0x96,0x6c,0xcd,0x1f,0x07,0xda,0xac};
            transfer(a->fd,-1,a->bytes,h);
            if(!memcmp(expected,h,sizeof h)) {
                sums=output("Boot.sha256");
                ok=capture(a->fd,0,boot_read);
                ok+=capture(a->fd,1,boot_read);
                finish(sums);
            } else message("Boot partition fingerprint mismatch. Skipped.\n");
        } else message("Unexpected NAND device layout. Skipped.\n");
    }
    message("Survey saved. %d boot images accepted. No raw partition map or full recovery guarantee.\n",ok);
    finish(logfile);
    logfile=NULL;
    if(syncfs(dirfd_usb)) fail("USB sync");
    printf("Finished: %s\n",folder);
    return boot && ok!=2?3:0;
}
