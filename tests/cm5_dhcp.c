/* SPDX-License-Identifier: MIT
 * In-memory Ethernet adapter. Use the actual Pi4000 interface and lwIP
 * DHCP client without access to a host interface or UDP socket. */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "bm_net.c"
#include "lwip/inet_chksum.h"
#include "lwip/prot/dhcp.h"

static uint32_t now;
static uint8_t packet[1600];
static unsigned message;
static const uint8_t mac[] = {2,0,0,0,0,1};

void kprintf(const char *fmt, ...) { (void)fmt; }
const uint8_t *bm_wlan_mac(void) { return mac; }
uint32_t bm_wlan_ms(void) { return now; }
int bm_wlan_tx(const uint8_t *eth, uint32_t n)
{
    if (n >= 285 && eth[12]==8 && !eth[13] && eth[23]==17 &&
        eth[35]==68 && eth[37]==67 && eth[282]==53) {
        memcpy(packet, eth, n);
        message = packet[284];
    }
    return 0;
}

static void lease_reply(uint8_t kind)
{
    /* Reuse the transaction ID, cookie and client address from discovery. */
    uint8_t *ip=packet+14, *udp=ip+20, *body=udp+8;
    memset(packet,255,6);
    packet[11]=2;
    const uint8_t server[]={192,0,2,1}, offered[]={192,0,2,42};
    memcpy(ip+12,server,4);
    memset(ip+16,255,4);
    ip[2]=1; ip[3]=72; /* 20 + 8 + 300 */
    ip[10]=ip[11]=0;
    uint16_t checksum=inet_chksum(ip,20);
    memcpy(ip+10,&checksum,2);
    udp[1]=67; udp[3]=68; udp[4]=1; udp[5]=52; udp[6]=udp[7]=0;
    body[0]=2;
    memcpy(body+16,offered,4);
    const uint8_t options[]={
        53,1,kind,54,4,192,0,2,1,51,4,0,0,14,16,
        1,4,255,255,255,0,3,4,192,0,2,1,255
    };
    memset(body+240,0,60);
    memcpy(body+240,options,sizeof options);
    message=0;
    eth_in(packet,342);
}

int main(void)
{
    char ip[16];
    lwip_init();
    for (int i=0;i<2;i++) {
        link_apply(1);
        assert(message==DHCP_DISCOVER && !bm_net_ip(ip));
        lease_reply(DHCP_OFFER);
        assert(message==DHCP_REQUEST);
        lease_reply(DHCP_ACK);
        assert(bm_net_ip(ip) && !strcmp(ip,"192.0.2.42"));
        assert(!strcmp(nif.hostname,"thea1200plus"));
        link_apply(0);
        assert(!bm_net_ip(ip));
        now+=10000;
        message=0;
    }
    puts("lwIP DHCP lease, link loss and second lease passed");
}
