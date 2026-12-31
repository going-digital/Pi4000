#include "case_leds.h"

/* Only the chipset core touches GPIO. Emu68 runs big endian. */
unsigned case_dim = 1, case_hd_seq;
static struct case_state state;
static unsigned levels;
static int enabled;

#ifdef BCM2712
/* RP1 bank 0 and PCIe2 status, mapped in start.c. */
#define IO_BASE   0xf24a0000u
#define RIO_BASE  0xf24a4000u
#define PADS_BASE 0xf24a8000u
#define SET_OUT   (RIO_BASE + 0x2000)
#define CLR_OUT   (RIO_BASE + 0x3000)
#else
#define GPIO_BASE 0xf2200000u
#define SET_OUT   (GPIO_BASE + 0x1c)
#define CLR_OUT   (GPIO_BASE + 0x28)
#endif

#ifndef CASE_LED_TEST
static uint32_t read_reg(uintptr_t addr)
{
    return __builtin_bswap32(*(volatile uint32_t *)addr);
}

static void write_reg(uintptr_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = __builtin_bswap32(value);
}
#endif

static void drive(unsigned mask)
{
    unsigned changed = mask ^ levels;
    if (changed & mask) write_reg(SET_OUT, changed & mask);
    if (changed & levels) write_reg(CLR_OUT, changed & levels);
    levels = mask;
}

int case_led_init(void)
{
    if (enabled) return 1;
#ifdef BCM2712
    /* Require both PHY link and data link active before accessing RP1. */
    uint32_t status = read_reg(0xf24ac068u);
    if (status == 0xffffffffu || (status & 0x30u) != 0x30u) return 0;
    write_reg(RIO_BASE + 0x3004, CASE_ALL); /* OE clear */
#endif
    write_reg(CLR_OUT, CASE_HD | CASE_FD);
    write_reg(SET_OUT, CASE_PWR);
    levels = CASE_PWR;
#ifdef BCM2712
    for (unsigned pin = 23; pin <= 25; ++pin) {
        write_reg(PADS_BASE + 4 + pin * 4, 0x50); /* 4 mA, no pulls */
        write_reg(IO_BASE + 4 + pin * 8, 5);      /* SYS_RIO */
    }
    write_reg(RIO_BASE + 0x2004, CASE_ALL); /* OE set */
#else
    /* BCM2711 GPFSEL2: preserve the audio pins and other neighbours. */
    uint32_t sel = read_reg(GPIO_BASE + 8);
    write_reg(GPIO_BASE + 8, (sel & ~(0777u << 9)) | (0111u << 9));
#endif
    enabled = 1;
    return 1;
}

/* Do not freeze on a dark PWM phase or leave activity lit while parked. */
void case_led_park(void)
{
    if (enabled) drive(CASE_PWR);
}

void case_led_tick(uint64_t now, uint64_t hz, int motor)
{
    if (!enabled) return;
    drive(case_levels(&state, now, hz,
                      __atomic_load_n(&case_hd_seq, __ATOMIC_RELAXED), motor,
                      __atomic_load_n(&case_dim, __ATOMIC_RELAXED)));
}
