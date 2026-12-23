// SPDX-License-Identifier: MIT
// Network worker only. Read-only lab kernels never update boot selection on disk.
#include "bm_sd.h"
#include "cm5_watch.h"
static struct cm5_watch watch;
static unsigned pending_action;
static uint32_t accepted_at;
#ifdef CM5_DEPLOY
int lab_restarting(void) { return pending_action != 0; }
#endif

static uint32_t pm_le(uint32_t x)
{
#ifdef __AARCH64EB__
    return __builtin_bswap32(x);
#else
    return x;
#endif
}

static void feed_watchdog(void)
{
    volatile uint32_t *rstc = (volatile uint32_t *)0xf210001cul;
    volatile uint32_t *wdog = (volatile uint32_t *)0xf2100024ul;
    uint32_t mode = pm_le(*rstc);
    *wdog = pm_le(0x5a000000u | (15u << 16));
    *rstc = pm_le(0x5a000000u | (mode & ~0x30u) | 0x20u);
    __asm__ volatile("dsb sy" ::: "memory");
}

#ifndef CM5_TRIAL
static int set_tryboot(void)
{
    extern int aga_mbox_property(uint32_t *,uint32_t);
    // Raspberry Pi SET_REBOOT_FLAGS, bit zero requests tryboot.txt once.
    uint32_t req[8] __attribute__((aligned(64))) = {
        pm_le(28), 0, pm_le(0x38064), pm_le(4), 0, pm_le(1), 0
    };
    return !aga_mbox_property(req,28) && pm_le(req[1]) == 0x80000000u &&
           (pm_le(req[4]) & 0x80000000u);
}
#endif

void lab_contact(void)
{
    watch.contact = bm_wlan_ms();
}

int lab_control(unsigned action)
{
    if (pending_action) return 0;
    if (action == LAB_TRY) {
#ifdef CM5_TRIAL
        return 0;
#else
#ifdef CM5_DEPLOY
        if (!deploy_valid()) return 0;
#endif
        if (!set_tryboot()) return 0;
#endif
    }
    pending_action = action;
    accepted_at = bm_wlan_ms();
    return 1;
}

static void managed_poll(uint32_t now)
{
#ifdef CM5_TRIAL
    const int trial = 1;
#else
    const int trial = 0;
#endif
    if (cm5_feed_due(&watch, now, lab_frames(), trial))
        feed_watchdog();
    // Give lwIP and SDIO time to transmit the authenticated acknowledgement.
    if (!pending_action || now - accepted_at < 750) return;
    if (pending_action != LAB_RESET) bm_pi_reboot();
    extern void frf_vcia_guest_soft_reset_request(void);
    frf_vcia_guest_soft_reset_request();
    pending_action = 0;
}
