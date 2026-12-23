// SPDX-License-Identifier: MIT
// Opt-in development image. The key is outside the Amiga and transfer trees.
#include "lab.h"
#include "bm_crypto.h"
#include "lwip/udp.h"
static struct udp_pcb *lab_pcb;
static uint8_t lab_key[32];
static int lab_enabled;
static void lab_load(void) {
    bm_file_t f;
    if (!bm_fat_find("p4lab.key", &f) && !f.is_dir && f.size == 32 &&
        bm_fat_read(&f, lab_key, 32) == 32) {
        for (unsigned i = 0; i < 32; i++)
            lab_enabled |= lab_key[i];
#ifdef CM5_DEPLOY
        uint8_t pub[32];
        if (lab_enabled && !bm_fat_find("p4sign.pub",&f) && !f.is_dir &&
            f.size==32 && bm_fat_read(&f,pub,32)==32)
            deploy_init(pub,lab_key);
#endif
    }
}
static void lab_receive(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr,
                        u16_t port) {
    (void)arg;
    static uint8_t req[LAB_REQUEST_MAX], reply[LAB_MAX];
    if (!p)
        return;
    if (p->tot_len >= 58 && p->tot_len <= sizeof req &&
        ip4_addr_netcmp(ip_2_ip4(addr), netif_ip4_addr(&nif), netif_ip4_netmask(&nif)) &&
        pbuf_copy_partial(p, req, p->tot_len, 0) == p->tot_len) {
        unsigned n = lab_packet(req, p->tot_len, reply, bm_wlan_ms());
        if (n) {
            struct pbuf *r = pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM);
            if (r) {
                if (pbuf_take(r, reply, n) == ERR_OK)
                    udp_sendto(pcb, r, addr, port);
                pbuf_free(r);
            }
        }
    }
    pbuf_free(p);
}
static void lab_link(void) {
    static uint32_t address, last;
    uint32_t ip = link_is_up ? netif_ip4_addr(&nif)->addr : 0;
    if (!lab_enabled)
        return;
    if (address != ip && lab_pcb) {
        udp_remove(lab_pcb);
        lab_pcb = NULL;
    }
    address = ip;
    if (!ip)
        return;
    if (!lab_pcb) {
        lab_pcb = udp_new();
        if (!lab_pcb)
            return;
        if (udp_bind(lab_pcb, IP_ANY_TYPE, 40768) != ERR_OK) {
            udp_remove(lab_pcb);
            lab_pcb = NULL;
            return;
        }
        // Bind the session to the board and link establishment time. No counter
        // writes to eMMC. Re-provision a fresh per-device key for each test cycle.
        uint64_t ticks, session;
        __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
        uint8_t seed[18], digest[32];
        memcpy(seed, &ticks, 8);
        memcpy(seed + 8, bm_wlan_mac(), 6);
        memcpy(seed + 14, &ip, 4);
        bm_hmac_sha256(lab_key, 32, seed, sizeof seed, digest);
        memcpy(&session, digest, 8);
#ifdef BCM2712
#ifdef CM5_DEPLOY
        lab_init(lab_key, session, "BCM2712/recovery/" LAB_BUILD "+deploy1");
#elif defined(CM5_HYBRID_ADF)
        lab_init(lab_key, session, "BCM2712/trial/" LAB_BUILD "+state1");
#elif defined(CM5_HYBRID_CORPUS) && defined(CM5_RAM512)
        lab_init(lab_key, session, "BCM2712/trial/" LAB_BUILD "+ram512");
#elif defined(CM5_HYBRID_CORPUS)
        lab_init(lab_key, session, "BCM2712/trial/" LAB_BUILD "+hybrid1");
#elif defined(CM5_CPU_TRIAL)
        lab_init(lab_key, session, "BCM2712/trial/" LAB_BUILD "+cpu-" CM5_CPU_NAME);
#elif defined(CM5_NVME_CHECK)
        lab_init(lab_key, session, "BCM2712/trial/" LAB_BUILD "+gap1");
#elif defined(CM5_JOBS)
        lab_init(lab_key, session, "BCM2712/trial/" LAB_BUILD "+jobs2");
#elif defined(CM5_MANAGED_LAB)
        lab_init(lab_key, session, "BCM2712/" CM5_ROLE "/" LAB_BUILD);
#else
        lab_init(lab_key, session, "BCM2712/" LAB_BUILD);
#endif
#else
        lab_init(lab_key, session, "BCM2711/" LAB_BUILD);
#endif
        udp_recv(lab_pcb, lab_receive, NULL);
    }
    uint32_t now = bm_wlan_ms();
    if (now - last >= 2000) {
        last = now;
        extern int aga_soc_status(uint32_t *, uint32_t *);
        uint32_t mc = 0xffffffffu, thr = 0;
        if (aga_soc_status(&mc, &thr))
            mc = 0xffffffffu;
#ifdef BCM2712
        extern uint32_t thea_jit_total;
        lab_stats(thea_jit_total, mc, thr);
#else
        lab_stats(0, mc, thr);
#endif
    }
}
