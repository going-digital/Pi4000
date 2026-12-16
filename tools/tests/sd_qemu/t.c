/* Host test of the Pi 4 SD driver in QEMU: blocks one by one and several in one
   command, in every combination, unaligned buffers, transfers broken off.
   SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "bm_sd.h"
#define UART 0x3f201000ul
#ifdef __AARCH64EB__
#define SW(x) __builtin_bswap32(x)
#else
#define SW(x) (x)
#endif
static void pc(char c){ while(SW(*(volatile uint32_t*)(UART+0x18)) & 0x20){} *(volatile uint32_t*)UART=SW((uint32_t)c); }
void *memcpy(void *d,const void *s,size_t n){ uint8_t *a=d; const uint8_t *b=s; while(n--) *a++=*b++; return d; }
void *memset(void *d,int c,size_t n){ uint8_t *a=d; while(n--) *a++=(uint8_t)c; return d; }
void kprintf(const char *f, ...){ va_list v; va_start(v,f); for(;*f;f++){ if(*f!='%'){ pc(*f); continue; } f++; while(*f>='0'&&*f<='9') f++;
  if(*f=='s'){ const char *s=va_arg(v,const char*); while(*s) pc(*s++); }
  else if(*f=='u'||*f=='d'){ long x=*f=='d'?va_arg(v,int):(long)va_arg(v,unsigned); if(x<0){pc('-');x=-x;} char b[20]; int n=0; do{ b[n++]='0'+x%10; x/=10; }while(x); while(n) pc(b[--n]); }
  else if(*f=='x'){ unsigned x=va_arg(v,unsigned); for(int i=28;i>=0;i-=4) pc("0123456789abcdef"[(x>>i)&15]); } } va_end(v); }
uint32_t get_clock_rate(uint32_t id){ (void)id; return 0; }
extern int test_force_single(int on);
static uint8_t wb[1600*512+8], rb[1600*512+8];
static uint32_t seed=1; static uint8_t rnd(void){ seed=seed*1103515245u+12345u; return (uint8_t)(seed>>16); }
static int fails;
static void one(uint32_t lba, uint32_t n, int woff, int roff, int wsingle, int rsingle){
  uint8_t *w=wb+woff, *r=rb+roff;
  for(uint32_t i=0;i<n*512;i++) w[i]=rnd();
  test_force_single(wsingle); int a=bm_sd_write(lba,n,w);
  for(uint32_t i=0;i<n*512;i++) r[i]=0x55;
  test_force_single(rsingle); int b=bm_sd_read(lba,n,r);
  int bad=0; for(uint32_t i=0;i<n*512;i++) if(w[i]!=r[i]){ bad=1; break; }
  if(a||b||bad){ fails++; kprintf("FAIL lba %u n %u woff %d roff %d ws %d rs %d: w %d r %d cmp %d\n",lba,n,woff,roff,wsingle,rsingle,a,b,bad); }
}
int main(void){
  int rc=bm_sd_init(); kprintf("init %d, %u sectors\n",rc,bm_sd_sectors()); if(rc) { kprintf("DONE fails 1\n"); return 1; }
  static const uint32_t ns[]={1,2,3,7,64,128,129,1024,1025,1500};
  uint32_t lba=2048;
  for(unsigned k=0;k<sizeof ns/sizeof ns[0];k++) for(int m=0;m<4;m++) for(int al=0;al<2;al++){ one(lba,ns[k],al?1:0,al?3:0,m&1,(m>>1)&1); lba+=ns[k]+5; }
  /* neighbours untouched: write a frame, a multi write inside, check the frame */
  for(uint32_t i=0;i<10*512;i++) wb[i]=0xA5; test_force_single(1); bm_sd_write(100000,10,wb);
  one(100002,6,0,0,0,0);
  test_force_single(1); bm_sd_read(100000,10,rb); int bad=0; for(int i=0;i<1024;i++) if(rb[i]!=0xA5||rb[8*512+i]!=0xA5) bad=1; if(bad){fails++; kprintf("FAIL neighbours\n");}
  /* a read past the end of the card: must fail and the driver must work afterwards */
  test_force_single(0); int e=bm_sd_read(bm_sd_sectors()-2,8,rb); kprintf("read over the end: %d\n",e);
  one(5000,16,0,0,0,0); one(5100,16,0,0,1,1);
  e=bm_sd_write(bm_sd_sectors()-2,8,wb); kprintf("write over the end: %d\n",e);
  one(5200,300,0,0,0,0);
  /* a transfer broken off in the middle: the driver recovers, does the blocks one by one */
  { extern void test_break_at(unsigned); extern int test_multi_off(void);
    for(int k=0;k<2;k++){ test_force_single(0); test_break_at(k?0:5); uint8_t *w=wb; for(int i=0;i<40*512;i++) w[i]=rnd();
      int a=bm_sd_write(7000+k*100,40,w); test_break_at(0xffffffffu); int b=bm_sd_read(7000+k*100,40,rb); int bad=0; for(int i=0;i<40*512;i++) if(w[i]!=rb[i]) bad=1;
      test_break_at(k?0:7); for(int i=0;i<40*512;i++) rb[i]=0; int c=bm_sd_read(7000+k*100,40,rb); test_break_at(0xffffffffu); for(int i=0;i<40*512;i++) if(w[i]!=rb[i]) bad|=2;
      kprintf("broken off at %d: write %d read %d reread %d cmp %d, multi off %d\n",k?0:5,a,b,c,bad,test_multi_off()); if(a||b||c||bad) fails++; }
    one(8000,200,0,0,0,0);
    /* three failures in a row switch it off for good */
    test_force_single(0); test_break_at(1); for(int k=0;k<3;k++) bm_sd_read(9000,8,rb); test_break_at(0xffffffffu); kprintf("after 3 failures: multi off %d\n",test_multi_off()); if(!test_multi_off()) fails++;
    for(int i=0;i<8*512;i++) wb[i]=rnd(); bm_sd_write(9000,8,wb); bm_sd_read(9000,8,rb); for(int i=0;i<8*512;i++) if(wb[i]!=rb[i]){ fails++; break; } }
  kprintf("DONE fails %d\n",fails); return 0; }
