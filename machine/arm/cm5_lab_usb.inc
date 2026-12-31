// SPDX-License-Identifier: MIT
// USB-C diagnostic builds only. The USB cable is trusted. No filesystem
// operations, password input or arbitrary command execution on this channel.
// Core 1 publishes one complete record. Core 2 owns radio and network state.
static struct {
    uint8_t record[120];
    unsigned used, ready;
    uint32_t last;
} provision;

void cm5_lab_receive(const uint8_t *bytes, unsigned size, uint32_t ms)
{
    static const uint8_t magic[] = "P4W1";
    if (__atomic_load_n(&provision.ready,__ATOMIC_ACQUIRE)) return;
    if (ms - provision.last > 1000) {
        cm5_clear(provision.record,sizeof provision.record);
        provision.used=0;
    }
    provision.last=ms;
    while (size--) {
        uint8_t v=*bytes++;
        if (provision.used<4 && v!=magic[provision.used]) {
            provision.used=0;
            if (v!=magic[0]) continue;
        }
        provision.record[provision.used++]=v;
        if (provision.used==sizeof provision.record) {
            provision.used=0;
            __atomic_store_n(&provision.ready,1,__ATOMIC_RELEASE);
            return;
        }
    }
}

static void provision_poll(void)
{
    static uint32_t last;
    uint32_t now=bm_wlan_ms();
    if (now-last>=5000) {
        last=now;
        char ip[16];
        kprintf("[LAB] frames=%u radio=%d scan=%d IP=%s controller=%u\n",
                lab_frames(),bm_wlan_state(),bm_wlan_count(),bm_net_ip(ip)?ip:"-",!!lab_pcb);
    }
    if (!__atomic_load_n(&provision.ready,__ATOMIC_ACQUIRE)) return;
    uint8_t *p=provision.record,digest[32];
    bm_sha256_t sha;
    bm_sha256_init(&sha);
    bm_sha256_update(&sha,p,104);
    bm_sha256_final(&sha,digest);
    unsigned nonzero=0;
    for (unsigned i=72;i<104;i++) nonzero|=p[i];
    if (memcmp(digest,p+104,16)) {
        kprintf("[LAB] incomplete USB record\n");
    } else if (p[4]==1) {
        bm_wlan_request_on(1);
        bm_wlan_request_scan();
        kprintf("[LAB] scanning\n");
    } else if (p[4]==2 && p[5] && p[5]<=32 && nonzero && !lab_pcb) {
        cm5_clear(&candidate,sizeof candidate);
        memcpy(candidate.ssid,p+8,p[5]);
        memcpy(candidate.pmk,p+40,32);
        memcpy(lab_key,p+72,32);
        lab_enabled=1;
        remember=0;
        retry_wait=0;
        bm_wlan_request_on(1);
        join_profile(&candidate);
        kprintf("[LAB] session join requested\n");
    } else if (p[4]==3) {
        bm_wlan_request_on(0);
        cm5_clear(lab_key,sizeof lab_key);
        cm5_clear(&candidate,sizeof candidate);
        if (lab_pcb) {udp_remove(lab_pcb);lab_pcb=NULL;}
        lab_enabled=0;
        kprintf("[LAB] session closed\n");
    } else kprintf("[LAB] USB request refused\n");
    cm5_clear(digest,sizeof digest);
    cm5_clear(p,sizeof provision.record);
    __atomic_store_n(&provision.ready,0,__ATOMIC_RELEASE);
}
