// SPDX-License-Identifier: MPL-2.0
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/fs.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define MIB (1024ULL*1024)
#ifndef PART
#define PART (1024*MIB)
#endif
extern void sha_start(void),sha_feed(const void *,size_t),sha_finish(unsigned char *);
static char folder[]="/mnt/FlashBackup/run.XXXXXX";
static FILE *logfile,*manifest,*sums;
static int dirfd_usb,limited;
static unsigned count;
static uint64_t total;
static struct source { char name[64]; int fd; uint64_t bytes; } sources[128];

static void message(const char *fmt,...)
{
    va_list ap;
    va_start(ap,fmt); vprintf(fmt,ap); va_end(ap);
    if(logfile) {
        va_start(ap,fmt); vfprintf(logfile,fmt,ap); va_end(ap);
        fflush(logfile);
    }
}

static void fail(const char *why)
{
    int e=errno;
    message("STOPPED - %s (%s). No verified backup.\n",why,e?strerror(e):"check failed");
    exit(1);
}

static FILE *output(const char *name)
{
    int fd=open(name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
    if(fd<0) fail(name);
    FILE *f=fdopen(fd,"w");
    if(!f) fail(name);
    return f;
}

static void finish(FILE *f)
{
    if(fflush(f) || ferror(f) || fsync(fileno(f)) || fclose(f)) fail("USB flush");
}

static void inventory(const char *path)
{
    char line[1024];
    FILE *f=fopen(path,"r");
    if(!f) return;
    fprintf(logfile,"\n%s\n",path);
    while(fgets(line,sizeof line,f)) fputs(line,logfile);
    fclose(f);
}

static int field(const char *base,const char *attr,char *buf,size_t size)
{
    char path[512];
    snprintf(path,sizeof path,"%s/%s",base,attr);
    FILE *f=fopen(path,"r");
    if(!f) return 0;
    int ok=fgets(buf,size,f)!=NULL;
    fclose(f);
    if(ok) buf[strcspn(buf,"\r\n")]=0;
    return ok;
}

static void destination(void)
{
    struct stat st,root;
    char link[128],path[4096];
    if(lstat("/mnt",&st) || !S_ISDIR(st.st_mode) ||
       lstat("/mnt/FlashBackup",&root) || !S_ISDIR(root.st_mode) ||
       root.st_dev!=st.st_dev) fail("invalid USB directory");
    snprintf(link,sizeof link,"/sys/dev/block/%u:%u",major(st.st_dev),minor(st.st_dev));
    if(!realpath(link,path) || !strstr(path,"/usb") || !strstr(path,"/block/sd"))
        fail("cannot confirm /mnt is a USB disk via sysfs");
    if(!mkdtemp(folder) || chdir(folder)) fail("create new USB directory");
    dirfd_usb=open(".",O_RDONLY|O_DIRECTORY);
    if(dirfd_usb<0) fail("open USB directory");
    logfile=output("Inventory.txt");
    message("USB %s\nFolder %s\n",path,folder);
    inventory("/proc/partitions");
    inventory("/proc/mtd");
    inventory("/proc/self/mountinfo");
}

static void add(const char *base,const char *name,int mtd)
{
    char path[128],buf[128];
    unsigned ma,mi;
    struct stat st;
    if(count>=128 || strlen(name)>=64) fail("too many devices");
    snprintf(path,sizeof path,"/dev/%s",name);
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if(fd<0 || fstat(fd,&st) || !(mtd?S_ISCHR(st.st_mode):S_ISBLK(st.st_mode)) ||
       !field(base,"dev",buf,sizeof buf) || sscanf(buf,"%u:%u",&ma,&mi)!=2 ||
       makedev(ma,mi)!=st.st_rdev) fail(path);
    uint64_t bytes=0;
    if(mtd) {
        if(!field(base,"size",buf,sizeof buf)) fail("MTD size");
        bytes=strtoull(buf,NULL,10);
    } else {
        if(ioctl(fd,BLKGETSIZE64,&bytes) || !field(base,"size",buf,sizeof buf) ||
           strtoull(buf,NULL,10)*512!=bytes) fail("block size mismatch");
    }
    if(!bytes || bytes>INT64_MAX || total>UINT64_MAX-bytes) fail("invalid capacity");
    struct source *s=&sources[count++];
    strcpy(s->name,name);
    s->bytes=bytes;
    s->fd=fd;
    total+=bytes;
    message("Read-only source %s  %" PRIu64 " bytes\n",path,bytes);
}

static void discover(void)
{
    DIR *d=opendir("/sys/class/block");
    if(!d) fail("block inventory");
    struct dirent *e;
    char path[512],buf[128],mmc[64]="";
    int boots=0;
    while((e=readdir(d))) {
        const char *n=e->d_name;
        if(*n=='.') continue;
        snprintf(path,sizeof path,"/sys/class/block/%s",n);
        message("Block %s\n",n);
        if(!strncmp(n,"mmcblk",6) && n[6] && !n[6+strspn(n+6,"0123456789")] &&
           field(path,"device/type",buf,sizeof buf) && !strcmp(buf,"MMC")) {
            if(*mmc || strlen(n)>32) fail("ambiguous MMC");
            strcpy(mmc,n);
        }
    }
    rewinddir(d);
    while((e=readdir(d))) {
        const char *n=e->d_name;
        snprintf(path,sizeof path,"/sys/class/block/%s",n);
        if(*mmc && !strncmp(n,mmc,strlen(mmc))) {
            const char *suffix=n+strlen(mmc);
            if(!*suffix || !strcmp(suffix,"boot0") || !strcmp(suffix,"boot1") ||
               !strncmp(suffix,"gp",2)) {
                if(!strncmp(suffix,"boot",4)) boots++;
                add(path,n,0);
            }
        } else if(!strncmp(n,"nand",4) && !n[4+strspn(n+4,"abcdefghijklmnopqrstuvwxyz0123456789")]) {
            limited=1;
            add(path,n,0);
        }
    }
    closedir(d);
    if(*mmc && boots!=2) {
        message("Both eMMC boot areas are not visible. Coverage is limited.\n");
        limited=1;
    }
    d=opendir("/sys/class/mtd");
    if(d) {
        while((e=readdir(d))) {
            const char *n=e->d_name;
            if(strncmp(n,"mtd",3) || !n[3] || n[3+strspn(n+3,"0123456789")]) continue;
            snprintf(path,sizeof path,"/sys/class/mtd/%s",n);
            limited=1;
            if(!field(path,"type",buf,sizeof buf)) fail("MTD type");
            message("MTD %s type %s\n",n,buf);
            add(path,n,1);
        }
        closedir(d);
    }
    FILE *mtd=fopen("/proc/mtd","r");
    if(mtd) {
        while(fgets(buf,sizeof buf,mtd)) {
            if(!strncmp(buf,"mtd",3)) limited=1;
        }
        fclose(mtd);
    }
    if(!*mmc) limited=1;
    if(limited) message("LIMITED coverage. Exposed regions only. Do not rely on this as a full restore image.\n");
    message("No RPMB, OTP, controller internals or NAND spare bytes. Live system, not an atomic snapshot.\n");
}

static unsigned char buf[1024*1024];
static void transfer(int in,int out,uint64_t size,unsigned char hash[32])
{
    sha_start();
    while(size) {
        ssize_t got=read(in,buf,size<sizeof buf?size:sizeof buf);
        if(got<0 && errno==EINTR) continue;
        if(got<=0) { if(!got) errno=EIO; fail("short or failed read"); }
        sha_feed(buf,got);
        for(ssize_t off=0;out>=0 && off<got;) {
            ssize_t n=write(out,buf+off,got-off);
            if(n<0 && errno==EINTR) continue;
            if(n<=0) fail("USB write");
            off+=n;
        }
        size-=got;
        if(size && size%(64*MIB)==0) {
            printf("  %llu MiB remaining in this read\r",(unsigned long long)(size/MIB));
        }
    }
    sha_finish(hash);
}

static void partname(char *dst,const struct source *s,uint64_t i)
{
    snprintf(dst,128,"%s.img.%06" PRIu64,s->name,i);
}

static void image(int verify)
{

    for(unsigned i=0;i<count;i++) {
        struct source *s=&sources[i];
        if(verify) {
            if(lseek(s->fd,0,SEEK_SET)!=0) fail("source rewind");
            posix_fadvise(s->fd,0,0,POSIX_FADV_DONTNEED);
        } else fprintf(manifest,"%s\t%" PRIu64 "\n",s->name,s->bytes);
        for(uint64_t off=0;off<s->bytes;off+=PART) {
            uint64_t len=s->bytes-off;
            if(len>PART) len=PART;
            char name[128],hex[65],record[256],line[256];
            unsigned char hash[32],check[32];
            partname(name,s,off/PART);
            message("%s %s (%" PRIu64 " bytes)\n",verify?"Verify":"Copy",name,len);
            if(!verify) {
                int fd=open(name,O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600);
                if(fd<0) fail(name);
                transfer(s->fd,fd,len,hash);
                if(fsync(fd) || close(fd)) fail("flush image");
            } else {
                int fd=open(name,O_RDONLY|O_NOFOLLOW);
                struct stat st;
                if(fd<0 || fstat(fd,&st) || (uint64_t)st.st_size!=len) fail(name);
                posix_fadvise(fd,0,0,POSIX_FADV_DONTNEED);
                transfer(fd,-1,len,hash);
                close(fd);
                puts("  Checking against flash again...");
                transfer(s->fd,-1,len,check);
                if(memcmp(hash,check,32)) { errno=0; fail("USB differs from source or live flash changed"); }
            }
            for(int j=0;j<32;j++) sprintf(hex+2*j,"%02x",hash[j]);
            snprintf(record,sizeof record,"%s  %s\n",hex,name);
            if(verify) {
                if(!fgets(line,sizeof line,sums) || strcmp(line,record)) fail("first-pass hash mismatch");
            } else if(fputs(record,sums)<0 || fflush(sums)) fail("hash write");
        }
    }
}

#include "nand.h"

int main(int argc,char **argv)
{
    setbuf(stdout,NULL);
    if(argc!=2) return 2;
    if(!strcmp(argv[1],"version")) { puts("THEA1200 FlashBackup 4"); return 0; }
    int boot=!strcmp(argv[1],"boot"),scan=!strcmp(argv[1],"survey");
    if(!boot && !scan && strcmp(argv[1],"image") && strcmp(argv[1],"info")) return 2;
    destination();
    discover();
    if(scan || boot) return survey(boot);
    if(!strcmp(argv[1],"info")) { finish(logfile); return 0; }
    if(!count) { errno=0; fail("no supported readable flash source, return Inventory.txt"); }
    struct statvfs fs;
    if(statvfs(".",&fs)) fail("USB free space");
    uint64_t avail=(uint64_t)fs.f_bavail*fs.f_frsize;
    if(total>avail || avail-total<64*MIB) { errno=ENOSPC; fail("insufficient USB space"); }
    message("Imaging %" PRIu64 " bytes. Keep power and USB connected.\n",total);
    manifest=output("Sizes.tsv");
    sums=output("SHA256SUMS");
    image(0);
    finish(manifest);
    finish(sums);
    if(syncfs(dirfd_usb)) fail("USB sync");
    sums=fopen("SHA256SUMS","r");
    if(!sums) fail("read hashes");
    image(1);
    if(fgetc(sums)!=EOF || ferror(sums)) fail("unexpected checksum list");
    fclose(sums);
    finish(logfile);
    logfile=NULL;
    FILE *flag=output("status.tmp");
    fprintf(flag,"%u %" PRIu64 "\n",count,total);
    finish(flag);
    const char *result=limited?"LIMITED":"VERIFIED";
    if(rename("status.tmp",result)) fail("completion marker");
    if(syncfs(dirfd_usb)) {
        unlink(result);
        fail("final USB sync");
    }
    printf("%s - %u regions checked twice. %s\n",result,count,folder);
    return limited?3:0;
}
