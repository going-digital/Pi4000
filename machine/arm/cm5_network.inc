/* SPDX-License-Identifier: MIT
 * Included by bm_net.c. Only the network service touches FAT and lwIP. */
#include "cm5_profiles.h"
#define WIFI_FILE "amiga/dat/cm5wifi.bin"
static cm5_profiles profiles;
static cm5_profile candidate;
static int cfg_loaded, cfg_dirty, cfg_error, remember;
static unsigned retry_index;
static uint32_t retry_at;
static int retry_wait;
static void cfg_load(void)
{
    bm_file_t f;
    if (!bm_fat_find(WIFI_FILE, &f)) {
        if (f.is_dir || f.size != sizeof profiles ||
            bm_fat_read(&f, &profiles, sizeof profiles) != sizeof profiles || !cm5_valid(&profiles)) {
            cm5_clear(&profiles, sizeof profiles);
            cfg_error = 1;
            kprintf("[NET] Invalid CM5 profile file, automatic connection disabled\n");
        }
    }
    cfg_loaded = 1;
}

static void cfg_write(void)
{
#ifdef CM5_STORAGE_RO
    kprintf("[NET] Read-only boot, profiles are temporary\n");
#else
    extern int bm_dat_dir(void);
    bm_file_t f;
    cm5_seal(&profiles);
    if (bm_fat_find(WIFI_FILE, &f)) {
        bm_dat_dir();
        if (bm_fat_create("amiga/dat", "cm5wifi.bin", 0, &f)) goto failed;
    }
    if (f.is_dir || bm_fat_rewrite(&f, &profiles, sizeof profiles)) goto failed;
    cm5_profiles check;
    int verified = !bm_fat_find(WIFI_FILE, &f) && f.size == sizeof check &&
                   bm_fat_read(&f, &check, sizeof check) == sizeof check &&
                   !memcmp(&check, &profiles, sizeof check);
    cm5_clear(&check, sizeof check);
    if (!verified) goto failed;
    cfg_error = 0;
    return;
failed:
    cfg_error = 1;
    kprintf("[NET] Could not save CM5 WLAN settings\n");
#endif
}

int bm_wlan_cfg_on(void) { return profiles.enabled; }
int bm_wlan_cfg_saved(char *ssid, char *pw)
{
    pw[0] = 0;
    if (!profiles.count) return 0;
    memcpy(ssid, profiles.network[0].ssid, 33);
    return 1;
}
int cm5_wifi_known(const char *ssid) { return cm5_find(&profiles, ssid) >= 0; }
#ifdef CM5_SMB
static int transfer_free(void);
#endif
const char *cm5_wifi_notice(void)
{
    if (!cfg_loaded) return "Starting";
#ifdef CM5_SMB
    if (!transfer_free()) return "Unmount xfer";
#endif
    if (cfg_error) return "Settings error";
#ifdef CM5_STORAGE_RO
    return "Session only";
#else
    return "";
#endif
}

#ifdef CM5_SMB
static char share_pw[64];
static int sharing;
extern int cm5_listener(int);
const char *bm_smb_password(void) { return share_pw; }
static int overlaps_transfer(const char *path)
{
    const char *root = "amiga/hdd/xfer";
    if (!path || !*path) return 0;
    while (*root && *path && (*path | 32) == (*root | 32)) { ++root; ++path; }
    return (!*root && (!*path || *path=='/')) || (!*path && (!*root || *root=='/'));
}
static int transfer_free(void)
{
    for (int i=0;i<8;i++) if (overlaps_transfer(bm_hd_unit_path(i))) return 0;
    for (int i=0;i<4;i++) if (overlaps_transfer(bm_flp_path(i))) return 0;
    return 1;
}

static void share_poll(int up)
{
    if (!sharing && !share_pw[0]) return;
    if (!up || !transfer_free()) cm5_clear(share_pw, sizeof share_pw);
    if (!sharing && share_pw[0]) {
        bm_file_t f;
        if ((bm_fat_find("amiga/hdd/xfer", &f) &&
             bm_fat_create("amiga/hdd", "xfer", 1, &f)) || !f.is_dir) {
            kprintf("[NET] Transfer folder unavailable\n");
            cm5_clear(share_pw, sizeof share_pw);
        }
    }
    if (sharing && share_pw[0]) return;
    sharing = cm5_listener(share_pw[0] != 0);
    if (!sharing) cm5_clear(share_pw, sizeof share_pw);
}
int cm5_sharing(void) { return sharing; }
void cm5_share_set(const char *pw)
{
    cm5_clear(share_pw, sizeof share_pw);
    if (!pw || sharing || strlen(pw)<12 || strlen(pw)>63 || bm_wlan_state()!=BM_WLAN_CONNECTED) return;
    for (const unsigned char *p=(const unsigned char *)pw; *p; ++p)
        if (*p<32 || *p>126) return;
    strcpy(share_pw, pw);
}
#endif

static void join_profile(const cm5_profile *p)
{
    char key[65];
    cm5_key_text(p, key);
    bm_wlan_request_join(p->ssid, key, 1);
    cm5_clear(key, sizeof key);
    retry_wait = 0;
}

void bm_wlan_cfg_set_on(int on)
{
    if (!cfg_loaded) return;
    profiles.enabled = !!on;
    cfg_dirty = 1;
    retry_index = retry_wait = remember = 0;
    cm5_clear(&candidate, sizeof candidate);
    bm_wlan_request_on(on);
    if (on && profiles.count) join_profile(&profiles.network[0]);
}

void cm5_wifi_forget(const char *ssid)
{
    if (cm5_forget(&profiles, ssid)) bm_wlan_cfg_set_on(0);
}

int cm5_wifi_connect(const char *ssid, const char *pw, int save)
{
    if (!profiles.enabled || !ssid[0] || strlen(ssid)>32) return 0;
    int i = cm5_find(&profiles, ssid);
    if (!pw[0] && i < 0) return 0;
    if (pw[0] && (strlen(pw)<8 || strlen(pw)>63)) return 0;
    cm5_clear(&candidate, sizeof candidate);
    if (!pw[0]) candidate = profiles.network[i];
    else {
        strcpy(candidate.ssid, ssid);
        bm_wpa_psk(pw, (const uint8_t *)ssid, strlen(ssid), candidate.pmk);
    }
    remember = save;
    join_profile(&candidate);
    return 1;
}

static void wifi_poll(uint32_t now, int associated)
{
    if (!profiles.enabled) return;
    int state = bm_wlan_state();
    if (state == BM_WLAN_CONNECTED) {
        retry_wait = retry_index = 0;
        if (associated && candidate.ssid[0] && !strcmp(candidate.ssid, bm_wlan_ssid())) {
            if (remember) { cm5_remember(&profiles, &candidate); cfg_dirty = 1; }
            cm5_clear(&candidate, sizeof candidate);
            remember = 0;
        }
    } else if (state == BM_WLAN_READY && profiles.count && !bm_wlan_scanning()) {
        if (!retry_wait) { retry_wait = 1; retry_at = now + 30000; }
        else if ((int32_t)(now - retry_at) >= 0) {
            cm5_clear(&candidate, sizeof candidate);
            remember = 0;
            retry_index = (retry_index+1) % profiles.count;
            join_profile(&profiles.network[retry_index]);
        }
    } else retry_wait = 0;
}
