/* SPDX-License-Identifier: MIT
 * Apple silicon host. Exercise the keyboard handler and software OSD renderer. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "aga_hvs.c"

void test_menu_init(void);
void aga_tone_get(int *b,int *g,int *w) { *b=0; *g=0; *w=1; }
int aga_hdmi_volume_get(void) { return 0; }
void aga_dim(int on) { (void)on; }
void frf_osd_set_cpu_pause(int on) { (void)on; }
void bm_log_ev(int a,int b,int c,uint32_t d) { (void)a;(void)b;(void)c;(void)d; }

static void press(int k)
{
    assert(aga_osd_key(k,0));
    aga_osd_key(k,1);
}
int main(int argc,char **argv)
{
    test_menu_init();
    hud_next = UINT64_MAX; /* no physical mailbox */
    press(0x7f); press(0x44);
    assert(osd_item()==OI_MODEL);
    press(0x4d);
    assert(osd_item()==OI_COPY);
    press(0x44);
    press(0x22); press(0x12); press(0x37); press(0x18);
    assert(!strcmp(profile_input,"demo"));
    press(0x44);
    assert(profile_result==1 && bm_osd_model_count()==2);
    press(0x4c); press(0x4e);
    assert(bm_osd_model_changed());
    press(0x44);
    assert(osd_confirm==OI_MODEL);
    press(0x4d);
    assert(!bm_osd_model_changed() && !osd_confirm);
    press(0x4d); press(0x4d);
    assert(osd_item()==OI_CPU);
    press(0x4f);
    assert(!strcmp(bm_osd_cpu_name(),"68060 Hybrid"));
    static uint32_t pixels[800*286];
    struct osd_fb fb={.d=pixels,.pitch=800,.sx=1,.sy=1,.bw=800,.bh=286,
                      .x0=80,.y0=15,.w=640,.h=256};
    osd_draw(&fb);
    int painted=0;
    for (int i=0;i<800*286;i++) painted+=pixels[i]!=0;
    assert(painted>10000);
    if (argc>1) {
        FILE *f=fopen(argv[1],"wb");
        assert(f);
        fprintf(f,"P6\n800 572\n255\n");
        for (int y=0;y<572;y++) for (int x=0;x<800;x++) {
            uint32_t v=pixels[(y/2)*800+x];
            fputc(v>>16,f);fputc(v>>8,f);fputc(v,f);
        }
        fclose(f);
    }
    for (int i=0;i<12 && osd_item()!=OI_CHIPSET;i++) press(0x4d);
    assert(osd_item()==OI_CHIPSET);
    press(0x4f);
    assert(bm_osd_ecs()==2);
    press(0x7f);
    assert(!osd_open);
    press(0x7e); press(4);
    assert(flp_drive==3 && flp_row==8 && !strcmp(flp_in(),"G.adf"));
    press(0x20); /* A */
    assert(flp_row==2);
    aga_osd_key(0x60,0); press(0x4d); aga_osd_key(0x60,1);
    assert(flp_row==12);
    press(0x7e); press(0x7f);
    press(0x4d); press(0x4d); press(0x4d); press(0x44);
    assert(osd_cat==OI_CAT_DRIVES);
    press(0x4d); press(0x4d); press(0x44);
    assert(osd_pick==0);
    press(0x22); /* D */
    assert(osd_pick_row==4);
    aga_osd_key(0x60,0); press(0x4d); aga_osd_key(0x60,1);
    assert(osd_pick_row==14);
    press(0x44);
    assert(bm_osd_hd_get(0)==14);
    puts("F11 keyboard, confirmation, CPU, chipset, rendering, DF3 and DH0 passed");
}

volatile uint32_t bm_kbd_hold_max_us, bm_key_latency_max_us, bm_key_latency_us;
volatile uint32_t bm_usb_loop_max_us, bm_vcia_gap_max_us, frf_osd_input_drained;
uint32_t frf_z3ram_size, frf_z3ram_guest_base;
int aga_disk_turbo;
volatile int aga_sandbox_active, aga_program_mode, aga_program_rtg_yield;
volatile uint32_t frf_cpu_ips;
volatile int aga_usb_audio_present;
