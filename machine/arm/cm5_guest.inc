// SPDX-License-Identifier: MIT
// Runs on the same core as lwIP. No netif or profile access from the JIT.
static void route_guest(const uint8_t *ip, unsigned len) {
    ip4_addr_t dest;
    memcpy(&dest.addr, ip + 16, 4);
    struct pbuf *p = pbuf_alloc(PBUF_LINK, len, PBUF_RAM);
    if (!p)
        return;
    if (pbuf_take(p, ip, len) == ERR_OK)
        nif.output(&nif, p, &dest);
    pbuf_free(p);
}
static int wireless_control(unsigned c, const char *name, const char *key) {
    switch (c) {
    case RADIO_ON:
    case RADIO_OFF:
        bm_wlan_cfg_set_on(c == RADIO_ON);
        return 1;
    case SCAN:
        if (!bm_wlan_cfg_on())
            return 0;
        bm_wlan_request_scan();
        return 1;
    case USE:
    case SAVE:
        return cm5_wifi_connect(name, key, c == SAVE);
    case FORGET:
        if (!cm5_wifi_known(name))
            return 0;
        cm5_wifi_forget(name);
        return 1;
    default:
        return 0;
    }
}
static void guest_service(uint32_t ms) {
    uint32_t ip = link_is_up ? lwip_ntohl(netif_ip4_addr(&nif)->addr) : 0;
    guest_poll(ms, ip, ip ? lwip_ntohl(ip_2_ip4(dns_getserver(0))->addr) : 0, route_guest,
               wireless_control);
    static uint32_t last;
    if (ms - last < 100)
        return;
    last = ms;
    int count = bm_wlan_count();
    for (int i = 0; i < count; i++) {
        const bm_wlan_net_t *ap = bm_wlan_net(i);
        if (ap)
            guest_network(i, ap->ssid, ap->rssi, ap->channel, ap->bssid, cm5_wifi_known(ap->ssid));
    }
    guest_notice(cm5_wifi_notice());
    guest_status(bm_wlan_state(), bm_wlan_ssid(), count);
}
