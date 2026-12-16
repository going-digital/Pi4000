/* The Pi 4 SD driver (machine/arm/bm_sd.c with bm_sd_emmc2.h) built for QEMU's
   raspi3b: its Arasan controller at 0x3f300000 is the same kind of SDHCI as the
   Pi 4's EMMC2. SPDX-License-Identifier: MIT */
#define EMMC2 0x3f300000ul
static unsigned test_break = 0xffffffffu;
#define BM_SD_TEST_BREAK test_break
#include "../../../machine/arm/bm_sd.c"
int test_force_single(int on){ s_multi_off=on; s_multi_fails=0; return 0; }
void test_break_at(unsigned b){ test_break=b; }
int test_multi_off(void){ return s_multi_off; }
