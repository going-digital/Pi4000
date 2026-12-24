/* SPDX-License-Identifier: MIT
 * Local socket-pair adapter for the real SMB and FAT implementations. */
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <stdarg.h>
#include "bm_smb.h"
#include "cm5_radio.h"
#include "bm_fat.h"
#include "bm_wlan.h"
uint32_t bm_rtc_dos(void) { return 0; }
static FILE *disk;
static int state, listener, busy;
static char target[33], key[65];
static const char *connected;
void kprintf(const char *fmt, ...) { (void)fmt; }
int bm_sd_init(void) { return 0; }
int bm_sd_read(uint32_t lba, uint32_t n, void *p)
{
    return fseek(disk,(long)lba*512,SEEK_SET) || fread(p,512,n,disk)!=n;
}
int bm_sd_write(uint32_t lba, uint32_t n, const void *p)
{
    return fseek(disk,(long)lba*512,SEEK_SET) || fwrite(p,512,n,disk)!=n || fflush(disk);
}
int bm_smb_in_use(const char *p) { (void)p; return 0; }
uint64_t bm_smb_unix_now(void) { return time(NULL); }
uint32_t bm_smb_random(void) { return arc4random(); }
uint32_t bm_smb_ms(void) { return (uint32_t)clock(); }
int bm_dat_dir(void) { return 0; }
void bm_wlan_request_on(int on) { state = on ? BM_WLAN_READY : BM_WLAN_OFF; }
int bm_wlan_state(void) { return state; }
int bm_wlan_scanning(void) { return 0; }
const char *bm_wlan_ssid(void) { return connected; }
void bm_wlan_request_join(const char *s, const char *k, int secure)
{
    assert(secure && strlen(k)==64);
    strcpy(target,s);
    strcpy(key,k);
}
int cm5_listener(int on) { return listener = on; }
const char *bm_hd_unit_path(int i) { return i==0 && busy ? "amiga/hdd/XFER" : "amiga/hdd/Work"; }
const char *bm_flp_path(int i) { (void)i; return ""; }
#include "cm5_network.inc"

static void test_profiles(void)
{
    uint8_t rsn[]={48,20,1,0,0,15,172,4,1,0,0,15,172,4,1,0,0,15,172,2,0,0};
    assert(cm5_personal(rsn,sizeof rsn));
    rsn[19]=8; /* SAE only */
    assert(!cm5_personal(rsn,sizeof rsn));
    rsn[19]=2;
    rsn[20]=64;
    assert(!cm5_personal(rsn,sizeof rsn));
    assert(overlaps_transfer("amiga/hdd") && overlaps_transfer("AMIGA/HDD/Xfer/a"));
    assert(!overlaps_transfer("amiga/hdd/xfer2"));
    cfg_load();
    assert(!bm_wlan_cfg_on() && !cm5_sharing());
    bm_wlan_cfg_set_on(1);
    assert(!cm5_wifi_connect("IEEE", "short", 1));
    assert(cm5_wifi_connect("IEEE","password",1));
    assert(!strcmp(key,"f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"));
    assert(!profiles.count);
    state=BM_WLAN_CONNECTED;
    connected="IEEE";
    wifi_poll(1, 0); /* A previous connection with the same name is insufficient. */
    assert(!profiles.count);
    wifi_poll(1, 1);
    assert(profiles.count==1);
    cfg_write();
    assert(!cfg_error);
    memset(&profiles,0,sizeof profiles);
    assert(bm_fat_mount(1)==0);
    cfg_load();
    assert(cm5_wifi_known("IEEE") && profiles.enabled);
    assert(cm5_wifi_connect("IEEE","",1));
    assert(cm5_wifi_connect("temp","temporary",0));
    connected="temp";
    wifi_poll(2, 1);
    assert(!cm5_wifi_known("temp"));
    assert(cm5_wifi_connect("second","long enough",1));
    connected="second";
    wifi_poll(3, 1);
    state=BM_WLAN_READY;
    wifi_poll(0xfffffff0, 0);
    wifi_poll(30000, 0);
    assert(!strcmp(target,"IEEE"));
    cm5_wifi_forget("second");
    assert(!profiles.enabled && !cm5_wifi_known("second"));
    cm5_seal(&profiles);
    assert(cm5_valid(&profiles));
    profiles.network[0].pmk[0]^=1;
    assert(!cm5_valid(&profiles));
    assert(!cm5_valid(&profiles));
    cm5_profiles many={0};
    for (int i=0;i<6;++i) {
        cm5_profile p={0};
        p.ssid[0]='A'+i;
        cm5_remember(&many,&p);
    }
    assert(many.count==4 && cm5_find(&many,"F")==0 && cm5_find(&many,"B")==-1);
    cm5_profile p=many.network[3];
    cm5_remember(&many,&p);
    assert(many.count==4 && cm5_find(&many,"C")==0);
    state=BM_WLAN_CONNECTED;
    cm5_share_set("short");
    share_poll(1);
    assert(!cm5_sharing());
    cm5_share_set("local test secret");
    share_poll(1);
    assert(cm5_sharing());
    busy=1;
    share_poll(1);
    assert(!cm5_sharing() && !bm_smb_password()[0]);
    busy=0;
    cm5_share_set("local test secret");
    share_poll(0);
    assert(!listener && !bm_smb_password()[0]);
}

int main(int argc,char **argv)
{
    assert(argc==3);
    FILE *reply=fdopen(dup(1),"wb");
    assert(reply && dup2(2,1)==1);
    disk=fopen(argv[1],"r+b");
    assert(disk && !bm_fat_mount(1));
    if (!strcmp(argv[2],"profiles")) {
        test_profiles();
        return fclose(disk);
    }
    state=BM_WLAN_CONNECTED;
    cm5_share_set("local test secret");
    share_poll(1);
    assert(listener);
    smb_conn_t *c=bm_smb_new();
    static uint8_t in[102400],out[BM_SMB_OUTCAP];
    while (fread(in,1,4,stdin)==4) {
        unsigned n=(in[1]<<16)|(in[2]<<8)|in[3];
        assert(n<=sizeof in && fread(in,1,n,stdin)==n);
        unsigned len=bm_smb_process(c,in,n,out,sizeof out);
        if (!len) break;
        assert(fwrite(out,1,len,reply)==len && !fflush(reply));
    }
    bm_smb_free(c);
    return fclose(disk);
}
