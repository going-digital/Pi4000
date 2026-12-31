/* Host regression: real floppy latch and case driver, mock GPIO registers. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "../machine/core/src/internal.h"
void aga_logf(aga_t *a,const char *fmt,...){(void)a;(void)fmt;}
void aga_intreq_set(aga_t *a,uint16_t bits){(void)a;(void)bits;}
int aga_dma_enabled(const aga_t *a,uint16_t mask){(void)a;(void)mask;return 0;}
extern int aga_disk_ndrives;

#define CASE_LED_TEST
static uint32_t read_reg(uintptr_t);
static void write_reg(uintptr_t, uint32_t);
#include "../machine/arm/case_leds.c"

static unsigned out, writes, config;
#ifdef BCM2712
static unsigned link_status, pads, mux;
#endif
static uint32_t read_reg(uintptr_t addr)
{
#ifdef BCM2712
    assert(addr == 0xf24ac068u);
    return link_status;
#else
    assert(addr == 0xf2200008u);
    return 0xdeadbeefu;
#endif
}
static void write_reg(uintptr_t addr, uint32_t v)
{
    ++writes;
    if (addr == SET_OUT || addr == CLR_OUT) {
        assert(!(v & ~CASE_ALL));
        if (addr == SET_OUT) out |= v;
        else out &= ~v;
        return;
    }
#ifdef BCM2712
    if (addr == RIO_BASE + 0x2004 || addr == RIO_BASE + 0x3004) {
        assert(v == CASE_ALL);
        config = addr == RIO_BASE + 0x2004;
        return;
    }
    for (unsigned p = 23; p <= 25; ++p) {
        if (addr == PADS_BASE + 4 + 4*p && v == 0x50) { pads |= 1u<<p; return; }
        if (addr == IO_BASE + 4 + 8*p && v == 5) { mux |= 1u<<p; return; }
    }
    assert(0);
#else
    assert(addr == 0xf2200008u);
    assert(v == ((0xdeadbeefu & ~0x3fe00u) | (1u<<9) | (1u<<12) | (1u<<15)));
    config = 1;
#endif
}

int main(void)
{
#ifdef BCM2712
    assert(!case_led_init() && !writes);
    link_status = 0x30;
#endif
    assert(case_led_init() && config && out == CASE_PWR);
#ifdef BCM2712
    assert(mux == CASE_ALL && pads == CASE_ALL);
#endif
    for (unsigned dir = 0; dir <= 3; ++dir)
        for (unsigned pra = 0; pra <= 3; ++pra) {
            case_cia(pra,dir);
            unsigned lit = 0;
            for (unsigned t = 0; t < 40000; t += 125) {
                case_led_tick(t,1000000,0);
                lit += !!(out & CASE_PWR);
            }
            assert(lit == ((dir & 2) && !(pra & 2) ? 320u : 80u));
        }
    case_cia(0,3);
    case_hd_seq = 2; /* Entire read between polls */
    case_led_tick(40000,1000000,0);
    assert(out == (CASE_PWR | CASE_HD));
    case_led_tick(140000,1000000,0);
    assert(out == CASE_PWR);
    case_hd_seq = 3;
    case_led_tick(141000,1000000,0);
    case_led_tick(600000,1000000,1);
    assert(out == CASE_ALL);
    case_hd_seq = 4;
    case_led_tick(601000,1000000,1);
    assert(out == CASE_ALL);
    case_led_tick(701000,1000000,1);
    assert(out == (CASE_PWR | CASE_FD));

    aga_t *a = calloc(1,sizeof(*a));
    assert(a && !aga_disk_motor_active(a));
    a->dsk = calloc(1,sizeof(disk_t));
    assert(a->dsk);
    aga_disk_ndrives = 2;
    aga_disk_cia_prb(a,0xff);
    aga_disk_cia_prb(a,0x77); /* DF0 motor on */
    aga_disk_cia_prb(a,0xff);
    assert(aga_disk_motor_active(a));
    aga_disk_cia_prb(a,0x6f); /* DF1 motor on */
    aga_disk_cia_prb(a,0xf7); /* DF0 off */
    assert(aga_disk_motor_active(a));
    aga_disk_cia_prb(a,0xef);
    assert(!aga_disk_motor_active(a));
    aga_disk_cia_prb(a,0x5f); /* absent DF2 */
    assert(!aga_disk_motor_active(a));
    case_led_park();
    assert(out == CASE_PWR);
    free(a->dsk);
    free(a);
    puts("Case LED tests passed");
}
