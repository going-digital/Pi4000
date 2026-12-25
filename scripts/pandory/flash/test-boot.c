// SPDX-License-Identifier: MPL-2.0
// Synthetic boot containers only. Never linked into the production executable.
#define main image_main
#include "image.c"
#undef main
#include <assert.h>
static int calls,mode;
static void put(unsigned char *b,int offset,uint32_t n) { memcpy(b+offset,&n,4); }
static int mock(int fd,int stage,void *dst,unsigned size)
{
    assert(fd==-1);
    unsigned char *p=dst;
    calls++;
    if(mode==1) return -1;
    memset(p,0,size);
    if(mode==2) return 0;
    unsigned offset=stage?20:12;
    if(stage) {
        put(p,16,0x89119800);
        put(p,36,mode==3?BOOT_MAX+4:65536);
    } else {
        memcpy(p+4,"eGON.BT0",8);
        put(p,16,mode==3?HEADER_READ+4:HEADER_READ);
        put(p,0x1f8+36,4); put(p,0x1f8+40,64); put(p,0x1f8+44,4096);
        p[0x1f8+60]=0xec;
    }
    unsigned sum=0x5f0a6c39;
    for(unsigned i=0;i<HEADER_READ;i+=4) sum+=word(p+i);
    put(p,offset,sum+(mode==4));
    if(mode==5 && calls==2) p[500]=1;
    return 0;
}
static unsigned char reference[STOCK_LEN],one[TAIL_READ],two[TAIL_READ];
static int simulated(int fd,int stage,void *dst,unsigned size)
{
    assert(fd==-1 && stage==1 && size==TAIL_READ);
    unsigned char *p=dst;
    memset(p,0,size);
    memcpy(p,reference,STOCK_LEN);
    calls++;
    if(mode==1) return -1;
    if(mode==2) p[1]^=1;
    if(mode==3) return 0;
    p+=STOCK_LEN;
    put(p,0,0xaa55a5a5);
    put(p,4,INFO_LEN);
    put(p,16,2); put(p,20,12); put(p,24,16);
    put(p,0x204,2);
    memcpy(p+0x208,"boot",4);
    memcpy(p+0x22c,"rootfs",6);
    unsigned sum=0xae15bc34;
    for(unsigned i=0;i<INFO_LEN;i+=4) sum+=word(p+i);
    put(p,8,sum);
    if(mode==4 || (mode==5 && calls==2)) p[20]^=1;
    return 0;
}

static void metadata_test(void)
{
    for(mode=1;mode<=5;mode++) {
        calls=0;
        assert(!tail_reads(-1,simulated,reference,one,two));
        assert(access("NandInfo.bin",F_OK)!=0);
    }
    calls=0;
    mode=0;
    read_metadata(-1,simulated,reference,STOCK_LEN);
    assert(!calls);
    FILE *f=fopen("/known.bin","rb");
    if(f) {
        assert(fread(reference,1,STOCK_LEN,f)==STOCK_LEN);
        fclose(f);
        read_metadata(-1,simulated,reference,STOCK_LEN);
        assert(calls==2 && !access("NandInfo.bin",F_OK));
        puts("Stock Boot1 fingerprint and simulated metadata PASS");
    } else assert(tail_reads(-1,simulated,reference,one,two));
}

// Optional offline test with the diagnostic header. No Boot0 code required.
// Fill the remainder with a simulated payload and match the additive sum.
static unsigned char sample[BOOT0_FULL];
static int full_reader(int fd,int stage,void *dst,unsigned size)
{
    assert(fd==-1 && stage==0);
    calls++;
    assert(calls<=4 && size==(calls<=2?HEADER_READ:BOOT0_FULL));
    unsigned char *p=dst;
    memcpy(p,sample,size);
    if(mode==1) p[0]^=1;
    if(mode==2 && calls==3) return -1;
    if(mode==3 && calls>=3) p[HEADER_READ-1]^=1;
    if(mode==4 && calls==4) p[size-1]^=1;
    if(mode==5 && calls>=3) p[size-1]^=1;
    if(mode==6 && calls==4) return -1;
    return 0;
}

static void exact_test(FILE *f)
{
    assert(fread(sample,1,64,f)==64 && fgetc(f)==EOF);
    fclose(f);
    assert(known_boot0(sample));
    uint32_t sum=0x5f0a6c39;
    for(unsigned i=0;i<64;i+=4) if(i!=12) sum+=word(sample+i);
    put(sample,BOOT0_FULL-4,word(sample+12)-sum);
    for(mode=1;mode<=6;mode++) {
        calls=0;
        assert(!capture(-1,0,full_reader));
        assert(calls==(mode==1?2:mode<=3?3:4));
        assert(access("Boot0.bin",F_OK)!=0);
    }
    mode=calls=0;
    assert(capture(-1,0,full_reader) && calls==4);
    struct stat st;
    assert(!stat("Boot0.bin",&st) && st.st_size==BOOT0_FULL);
    puts("Exact 48 KiB synthetic Boot0 PASS");
}

int main(void)
{
    logfile=output("Inventory.txt");
    char cmd[]="root=/dev/nandb partitions=boot@nanda:rootfs@nandb unrelated=value";
    partition_args(cmd);
    metadata_test();
    sums=output("Boot.sha256");
    for(mode=1;mode<=5;mode++) {
        calls=0;
        assert(!capture(-1,0,mock));
        assert(calls==(mode==1?1:2));
        assert(access("Boot0.bin",F_OK)!=0);
        calls=0;
        assert(capture(-1,1,mock)==0);
        assert(access("Boot1.bin",F_OK)!=0);
    }
    mode=0;
    FILE *fixture=fopen("/header.bin","rb");
    if(fixture) exact_test(fixture);
    else assert(capture(-1,0,mock)==1);
    assert(capture(-1,1,mock)==1);
    finish(sums);
    finish(logfile);
    puts("Synthetic boot cases PASS");
}
