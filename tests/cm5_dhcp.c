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
static unsigned message, outbound_len;
static uint8_t outbound[1600];
static const uint8_t mac[] = {2,0,0,0,0,1};

void kprintf(const char *fmt, ...) { (void)fmt; }
const uint8_t *bm_wlan_mac(void) { return mac; }
uint32_t bm_wlan_ms(void) { return now; }
int bm_wlan_tx(const uint8_t *eth, uint32_t n)
{
    if (n>=42 && n<=sizeof outbound && eth[12]==8 && !eth[13] && eth[23]==1) {
        memcpy(outbound,eth,n);
        outbound_len=n;
    }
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

// Inject an Amiga echo request into the real lwIP output path. Answer its
// ARP query, then return a reply through the same input hook as the radio.
static void relay(void)
{
    uint8_t d[44]={2,0x54,0x41,0x12,0,2,2,0x54,0x41,0x12,0,1,8,0,
        0x45,0,0,28,0,0,0,0,64,1,0,0,10,120,0,2,192,0,2,23,
        8,0,0,0,0x12,0x34,0,1};
    uint16_t c=inet_chksum(d+14,20);
    memcpy(d+24,&c,2);
    c=inet_chksum(d+34,8);
    memcpy(d+36,&c,2);
    for(unsigned i=0;i<44;i+=4)
        guest_write(i,((uint32_t)d[i]<<24)|(d[i+1]<<16)|(d[i+2]<<8)|d[i+3]);
    guest_write(SEND,42);
    outbound_len=0;
    guest_poll(now,0xc000022a,0,route_guest,NULL);
    uint8_t arp[]={2,0,0,0,0,1,2,0,0,0,0,23,8,6,0,1,8,0,6,4,0,2,
                   2,0,0,0,0,23,192,0,2,23,2,0,0,0,0,1,192,0,2,42};
    eth_in(arp,sizeof arp);
    assert(outbound_len>=42 && !memcmp(outbound+26,arp+38,4));
    assert(!inet_chksum(outbound+14,20) && !inet_chksum(outbound+34,8));
    assert(outbound[38]!=0x12);
    memcpy(outbound+26,arp+28,4);
    memcpy(outbound+30,arp+38,4);
    outbound[34]=outbound[36]=outbound[37]=0;
    c=inet_chksum(outbound+34,8);
    memcpy(outbound+36,&c,2);
    eth_in(outbound,42);
    assert(guest_read(RECV)==42 && guest_read(RX+36)%65536==0x1234);
    guest_write(RECV,0);
    guest_poll(now,0,0,route_guest,NULL);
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
        relay();
        link_apply(0);
        assert(!bm_net_ip(ip));
        now+=10000;
        message=0;
    }
    puts("lwIP DHCP lease, link loss and second lease passed");
}
