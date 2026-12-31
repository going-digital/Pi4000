/* Exercise the actual eMMC initialisation against a scripted SDHCI response. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { R_NONE=0, R_136=1, R_48=2, R_48B=3, F_CRC=8, F_INDEX=16, E_RESP0=16 };
static unsigned s_rca, s_ready, s_sectors, s_hc, step;
static uint32_t response;
static uint64_t clock_us;
static uint8_t csd[512];
static int fail_at;
#define kprintf(...) ((void)0)
static uint64_t now_us(void) { return clock_us; }
static void delay_us(unsigned n) { clock_us+=n; }
static unsigned erd(unsigned reg) { assert(reg==E_RESP0); return response; }
static int wait_tran(void) { return 0; }
static int set_clock(unsigned n) { assert(n==25000000); return 0; }
static int cmd(unsigned index,unsigned arg,unsigned flags,int data)
{
    static const unsigned seq[]={0,1,2,3,9,7,8};
    if (index==1 && !response) return 0;
    assert(step < sizeof seq/sizeof seq[0] && seq[step]==index);
    step++;
    if (index==1) assert(flags==R_48 && arg==0x40ff8000);
    if (index==3 || index==9 || index==7) assert(arg==65536);
    assert(data==(index==8));
    return fail_at==(int)index;
}
static int transfer_data(uint32_t *p,int read)
{
    assert(read==1);
    memcpy(p,csd,512);
    return 0;
}
#include "../machine/arm/cm5_mmc.h"

static void run(int rc)
{
    s_ready=step=s_sectors=clock_us=0;
    assert(mmc_init()==rc);
    assert(s_ready==(rc==0));
    if (rc) assert(s_sectors==0);
}
int main(void)
{
    response=0xc0300000;
    fail_at=-1;
    csd[213]=0xe0; csd[214]=0xa3; csd[215]=3;
    run(0);
    assert(s_sectors==61071360 && s_rca==1 && s_hc==1);
    csd[179]=1; run(-39);
    csd[179]=0; csd[61]=1; run(-39);
    memset(csd,0,sizeof csd); run(-40);
    fail_at=8; run(-38);
    response=0x80300000; run(-32);
    response=0; run(-33);
    puts("CM5 eMMC selection, capacity and invalid media tests passed");
}
