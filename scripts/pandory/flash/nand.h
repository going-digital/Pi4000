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

static void partition_args(char *cmd)
{
    for(char *s=strtok(cmd," \t\r\n");s;s=strtok(NULL," \t\r\n"))
        if(!strncmp(s,"partitions=",11) || !strncmp(s,"mtdparts=",9) ||
           !strncmp(s,"root=/dev/nand",14))
            message("Boot argument %s\n",s);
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
    char cmd[8192];
    if(field("/proc","cmdline",cmd,sizeof cmd)) partition_args(cmd);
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

enum { HEADER_READ=32768, BOOT0_FULL=49152, BOOT_MAX=8*1024*1024,
       STOCK_LEN=1261568, INFO_LEN=32768, TAIL_READ=STOCK_LEN+INFO_LEN };
_Static_assert(STOCK_LEN%16384==0,"package ends at NAND page boundary");
struct request { void *buffer; uint32_t length,padding; };
_Static_assert(sizeof(struct request)==16 && offsetof(struct request,length)==8,"native ARM64 ABI");

static int boot_read(int fd,int stage,void *dst,unsigned size)
{
    struct request r={dst,size,0};
    if(stage==0 && (size==HEADER_READ || size==BOOT0_FULL))
        return ioctl(fd,0x767dUL,&r);
    if(stage==1 && size>=HEADER_READ && size<=BOOT_MAX &&
       (!(size%HEADER_READ) || size==TAIL_READ))
        return ioctl(fd,0x767eUL,&r);
    return -1;
}

// Bind the extra read to the 64-byte header observed in run.mNdaIC.
static int known_boot0(const unsigned char *data)
{
    static const unsigned char expected[32]={
        0x0f,0xe4,0x33,0xf4,0x6b,0xce,0x79,0x07,0xb8,0x1a,0xb7,0x01,0x70,0x00,0x79,0x0b,
        0x28,0x81,0xf2,0xd4,0xaf,0x05,0x46,0x12,0x00,0x56,0x84,0x6a,0xaf,0x69,0x23,0xe3};
    unsigned char h[32];
    sha_start(); sha_feed(data,64); sha_finish(h);
    return !memcmp(h,expected,32);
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
    if(!stage && len==BOOT0_FULL && known_boot0(b)) return len;
    if(len<512 || len%4 || len>(stage?BOOT_MAX:HEADER_READ)) return 0;
    return len;
}

typedef int (*read_stage)(int,int,void *,unsigned);

static int boot0_diagnostics(int fd,read_stage reader,const unsigned char *a,unsigned char *b)
{
    memset(b,0xff,HEADER_READ);
    if(reader(fd,0,b,HEADER_READ)) {
        message("Boot0 second 32 KiB read failed. No header retained.\n");
        return 0;
    }
    unsigned same=0;
    while(same<HEADER_READ && a[same]==b[same]) same++;
    message("Boot0 identical prefix %u/%u bytes\n",same,HEADER_READ);
    if(same<64) return 0;
    // Only disclose the common fixed header, never arbitrary rejected payloads.
    fprintf(logfile,"Boot0 header64=");
    for(unsigned i=0;i<64;i++) fprintf(logfile,"%02x",a[i]);
    fputc('\n',logfile);
    unsigned zero=0,ff=0;
    for(unsigned i=0;i<same;i++) { zero+=a[i]==0; ff+=a[i]==255; }
    message("Boot0 matching bytes: zeros=%u ff=%u length16=%u length28=%u\n",
            zero,ff,word(a+16),word(a+28));
    for(unsigned i=1;i+20<=same;i++) {
        if(!memcmp(a+i,"eGON.BT0",8) || !memcmp(a+i,"TOC0.GLH",8))
            message("Boot0 signature candidate at byte %u\n",i);
    }
    // Parameter offsets from get_nand_para. Record only plausible geometry.
    const unsigned bases[]={0x1f8,0x2d4,0x2f4};
    for(unsigned i=0;i<3;i++) {
        unsigned base=bases[i];
        if(same<base+0x60) continue;
        const unsigned char *p=a+base;
        unsigned sec=word(p+0x24),pages=word(p+0x28),blocks=word(p+0x2c);
        if(sec<1 || sec>64 || (sec&(sec-1)) || pages<16 || pages>2048 ||
           blocks<128 || blocks>131072 || !p[60] || p[60]==255) continue;
        message("Boot0 candidate offset=%u sectors=%u pages=%u blocks=%u id=",base,sec,pages,blocks);
        for(int j=0;j<8;j++) message("%02x",p[60+j]);
        message(" start=%u next=%u logical=%u\n",word(p+84),word(p+88),word(p+92));
    }
    return same==HEADER_READ;
}

static const char *boot0_rejection(const unsigned char *a)
{
    unsigned len;
    if(!memcmp(a+4,"eGON.BT0",8)) len=word(a+16);
    else if(!memcmp(a,"TOC0.GLH",8)) {
        if(word(a+8)!=0x89119800) return "TOC0 magic mismatch";
        len=word(a+28);
    } else return "unrecognised Boot0 signature";
    if(len<512) return "declared length below 512";
    if(len==BOOT0_FULL) return "48 KiB header identity mismatch";
    if(len>HEADER_READ) return "declared length exceeds 32 KiB read limit";
    return "declared length not word aligned";
}

static void save_checked(const char *name,const unsigned char *a,unsigned len,FILE *list)
{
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
    if(memcmp(h,t,sizeof h)) fail("USB file comparison");
    for(int j=0;j<32;j++) fprintf(list,"%02x",h[j]);
    fprintf(list,"  %s\n",name);
    message("%s %u bytes. Two matching reads and checksum OK.\n",name,len);
}

// The packed driver structures are evidence, not a raw image of the MBR
// area. Keep them independent of the boot image and of each other.
static void preserve_layout(const unsigned char *p)
{
    message("FlashBackup 4 layout extracts. No raw MBR device accessed.\n");
    FILE *list=output("Layout.sha256");
    save_checked("VendorMap.bin",p+0x200,0xd88,list);
    save_checked("Partition.bin",p+0x1200,0x950,list);
    save_checked("FactoryBad.bin",p+0x1e00,0x800,list);
    finish(list);
    unsigned count=word(p+0x204),capacity=word(p+0x1440);
    message("Logical sectors=%u, map entries=%u. No raw MBR-area image.\n",capacity,count);
    if(count>0 && count<=24) {
        for(unsigned i=0;i<count;i++) {
            const unsigned char *e=p+0x208+36*i;
            unsigned addr=word(e+16),size=word(e+20);
            unsigned available=addr<capacity?capacity-addr:0;
            unsigned use=size && size<available?size:available;
            message("Entry %u start=%u length=%u clipped=%u mirror=%u\n",i,addr,size,use,
                    word(p+0x1200+24*i));
        }
    }
    unsigned n=0;
    while(n<512 && (word(p+0x1e00+n*4)>>16)!=65535) n++;
    message("Factory table entries=%u. Runtime retirement status unknown.\n",n);
}

static int physical_record(const unsigned char *p)
{
    if(word(p)!=0xaa55a5a5 || word(p+4)!=INFO_LEN) return 0;
    uint32_t sum=0;
    for(unsigned i=0;i<INFO_LEN;i+=4) sum+=i==8?0xae15bc34:word(p+i);
    return sum==word(p+8);
}

// A single fixed window from the start of the known package, no raw offsets.
static int tail_reads(int fd,read_stage reader,const unsigned char *original,
                      unsigned char *a,unsigned char *b)
{
    memset(a,0,TAIL_READ);
    memset(b,0xff,TAIL_READ);
    if(reader(fd,1,a,TAIL_READ) || memcmp(a,original,STOCK_LEN) ||
       reader(fd,1,b,TAIL_READ) || memcmp(b,original,STOCK_LEN)) {
        message("NAND information read failed or Boot1 changed.\n");
        return 0;
    }
    // All non-empty records in this kernel's nand_tbl have 2, 4, 8 or
    // 16 KiB pages. The stock package needs no additional page padding.
    const unsigned char *p=a+STOCK_LEN;
    if(memcmp(p,b+STOCK_LEN,INFO_LEN)) {
        message("NAND info differs across reads.\n");
        return 0;
    }
    if(!physical_record(p)) {
        message("No valid NAND record at %u (magic=%08x length=%u).\n",
                STOCK_LEN,word(p),word(p+4));
        return 0;
    }
    FILE *list=output("Nand.sha256");
    save_checked("NandInfo.bin",p,INFO_LEN,list);
    finish(list);
    preserve_layout(p);
    message("NAND record offset=%u start=%u next=%u logical=%u map_count=%u\n",
            STOCK_LEN,word(p+16),word(p+20),word(p+24),word(p+0x204));
    return 1;
}

static int metadata_saved;
static void read_metadata(int fd,read_stage reader,const unsigned char *boot,unsigned len)
{
    static const unsigned char stock[32]={
        0xdd,0x76,0xd0,0x2a,0x8f,0x3e,0x9e,0x8a,0xba,0x77,0x69,0x3a,0x1b,0x97,0x9a,0x85,
        0x1c,0x0b,0x46,0x39,0x3c,0x96,0x30,0x81,0x78,0x5e,0x27,0xd5,0x34,0x2e,0x4f,0x08};
    unsigned char h[32];
    sha_start(); sha_feed(boot,len); sha_finish(h);
    if(len!=STOCK_LEN || memcmp(h,stock,32)) {
        message("Boot1 fingerprint differs. No metadata request.\n");
        return;
    }
    unsigned char *a=malloc(TAIL_READ),*b=malloc(TAIL_READ);
    if(!a || !b) fail("NAND metadata buffers");
    metadata_saved=tail_reads(fd,reader,boot,a,b);
    if(!metadata_saved) message("NAND information unavailable.\n");
    free(a); free(b);
}

static int capture(int fd,int stage,int (*reader)(int,int,void *,unsigned))
{
    unsigned char *a=malloc(BOOT_MAX),*b=malloc(BOOT_MAX);
    if(!a || !b) fail("boot buffers");
    unsigned offset=0,len=0;
    const char *err="header read rejected";
    memset(a,0,HEADER_READ);
    if(reader(fd,stage,a,HEADER_READ)) goto done;
    if(!stage && !boot0_diagnostics(fd,reader,a,b)) {
        err="unstable or missing second read";
        goto done;
    }
    len=header(a,stage,&offset);
    err=stage?"unknown signature or invalid declared length":boot0_rejection(a);
    if(!len) goto done;
    // Never round the 48 KiB Boot0 request to 64 KiB.
    unsigned rounded=stage?((len+HEADER_READ-1)&~(HEADER_READ-1)):len;
    if(rounded>HEADER_READ) {
        memset(b,0,rounded);
        err="full read or header comparison failed";
        if(reader(fd,stage,b,rounded) || memcmp(a,b,HEADER_READ)) goto done;
        memcpy(a,b,len);
    }
    if(stage || len>HEADER_READ) memset(b,0xff,rounded);
    err="second read failed or changed";
    if((stage || len>HEADER_READ) && (reader(fd,stage,b,rounded) || memcmp(a,b,len))) goto done;
    uint32_t sum=0;
    for(unsigned i=0;i<len;i+=4) sum+=i==offset?0x5f0a6c39:word(a+i);
    err="additive checksum mismatch";
    if(sum!=word(a+offset)) {
        message("Boot%d checksum expected=%08x computed=%08x\n",stage,word(a+offset),sum);
        goto done;
    }
    const char *name=stage?"Boot1.bin":"Boot0.bin";
    save_checked(name,a,len,sums);
    if(fflush(sums) || fsync(fileno(sums))) fail("boot hashes");
    if(stage) {
        read_metadata(fd,reader,a,len);
    }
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
                if(fflush(logfile) || fsync(fileno(logfile))) fail("Boot0 report");
                ok+=capture(a->fd,1,boot_read);
                finish(sums);
            } else message("Boot partition fingerprint mismatch. Skipped.\n");
        } else message("Unexpected NAND device layout. Skipped.\n");
    }
    if(boot && match) nand_log();
    message("Survey saved. %d boot images accepted. Recovery remains unverified.\n",ok);
    finish(logfile);
    logfile=NULL;
    if(syncfs(dirfd_usb)) fail("USB sync");
    printf("Finished: %s\n",folder);
    return boot && (ok!=2 || !metadata_saved)?3:0;
}
