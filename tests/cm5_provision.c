// SPDX-License-Identifier: MIT
// Feed the actual CDC stream decoder from the Mac tool's synthetic records.
#include <assert.h>
#include <stdio.h>
#include "cm5_profiles.h"
#include "cm5_radio.h"

#define kprintf(...) ((void)0)
static cm5_profile candidate;
static int lab_enabled, remember, retry_wait, powered, scans, joins;
static void *lab_pcb;
static uint8_t lab_key[32];
static uint32_t bm_wlan_ms(void) { return 0; }
static void bm_wlan_request_on(int on) { powered=on; }
static void bm_wlan_request_scan(void) { scans++; }
static void udp_remove(void *pcb) { assert(pcb==lab_pcb); }
static void join_profile(cm5_profile *p) {
    assert(!strcmp(p->ssid,"Test AP"));
    assert(p->pmk[0]==1 && p->pmk[31]==32);
    joins++;
}
#include "cm5_lab_usb.inc"

int main(void)
{
    uint8_t data[3][120];
    assert(fread(data,120,3,stdin)==3);
    cm5_profiles saved;
    assert(fread(&saved,sizeof saved,1,stdin)==1);
    assert(cm5_valid(&saved) && saved.enabled && saved.count==1);
    assert(!strcmp(saved.network[0].ssid,"Test AP"));
    saved.network[0].pmk[2]^=1;
    assert(!cm5_valid(&saved));
    uint8_t nv[] = "#macaddr=b8:27:eb:74:f2:6c\nmacaddr=b8:27:eb:74:f2:6c\r\n";
    uint8_t mac[6]={2,3,4,5,0x6a,0x7b};
    assert(cm5_nvram_mac(nv,sizeof nv,mac));
    assert(!strcmp((char*)nv,"#macaddr=b8:27:eb:74:f2:6c\nmacaddr=02:03:04:05:6a:7b\r\n"));
    assert(!cm5_nvram_mac(nv,sizeof nv,mac));
    cm5_lab_receive(data[0],40,1);
    cm5_lab_receive(data[0],120,2000); // incomplete earlier transfer expired
    provision_poll();
    assert(scans==1 && powered);
    data[1][72]^=1;
    cm5_lab_receive(data[1],120,2100);
    provision_poll();
    assert(!joins && !lab_enabled);
    data[1][72]^=1;
    for (unsigned i=0;i<120;i++) cm5_lab_receive(&data[1][i],1,2200+i);
    provision_poll();
    assert(joins==1 && lab_enabled && lab_key[31]==42 && !remember);
    for(unsigned i=0;i<120;i++) assert(!provision.record[i]);
    lab_pcb=&candidate;
    cm5_lab_receive(data[2],64,2400);
    cm5_lab_receive(data[2]+64,56,2401);
    provision_poll();
    assert(!lab_pcb && !powered && !lab_enabled);
    for(unsigned i=0;i<32;i++) assert(!lab_key[i] && !candidate.pmk[i]);
    puts("Board address and USB scan, rejection, split join, clear and off passed");
}
