/* SPDX-License-Identifier: MPL-2.0 */
#include "m060_mmu.h"
#include <assert.h>
#include <stdio.h>

static uint32_t ram[4096];
static unsigned reads;
static bool readonly;
static bool read32(void *bus, uint32_t addr, uint32_t *value)
{
    reads++;
    if ((addr & 3) || addr >= sizeof(ram))
        return false;
    *value = ((uint32_t *)bus)[addr / 4];
    return true;
}
static bool write32(void *bus, uint32_t addr, uint32_t value)
{
    if (readonly || (addr & 3) || addr >= sizeof(ram))
        return false;
    ((uint32_t *)bus)[addr / 4] = value;
    return true;
}
int main(void)
{
    struct m060_mmu m = {.root = {0x200, 0x400}, .bus = ram, .read32 = read32, .write32 = write32};
    uint32_t pa = 0, va = 0xffffffff;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == va);
    m.ttr[0][0] = 0xfe018004;
    assert(m060_translate(&m, va, 0, 0, 1, &pa) == M060_WRITE_PROTECT);
    assert(!m060_translate(&m, va, 1, 0, 1, &pa));
    m.tcr = 0x8000;
    assert(m060_translate(&m, va, 0, 1, 0, &pa) == M060_ROOT);
    m.ttr[0][0] = 0;
    unsigned root = 0x200 / 4 + 127, pointer = 0x600 / 4 + 127, page = 0x800 / 4 + 63;
    ram[root] = 0x602;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_POINTER);
    ram[pointer] = 0x803;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_PAGE);
    ram[page] = 0x12345001;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0x12345fff);
    assert(ram[root] == 0x60a && ram[pointer] == 0x80b && ram[page] == 0x12345009);
    unsigned n = reads;
    assert(!m060_translate(&m, va - 1, 0, 0, 0, &pa) && reads == n);
    assert(!m060_translate(&m, va, 0, 0, 1, &pa) && ram[page] == 0x12345019);
    ram[page] = 0x23456001;
    assert(!m060_translate(&m, va, 0, 1, 0, &pa) && pa == 0x23456fff);
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0x12345fff);
    m060_flush(&m, 0, 1, va, 0);
    ram[root] |= 4;
    assert(m060_translate(&m, va, 0, 0, 1, &pa) == M060_WRITE_PROTECT && !(ram[page] & 16));
    ram[root] &= ~4u;
    ram[page] = 0x881;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_SUPERVISOR);
    ram[0x400 / 4 + 127] = 0x602;
    assert(!m060_translate(&m, va, 1, 0, 0, &pa));
    m060_flush(&m, 1, 1, 0, 0);
    m.tcr = 0xc000;
    ram[pointer] = 0x882;
    ram[page] = 0x902;
    ram[0x900 / 4] = 0x902;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_PAGE);
    ram[0x900 / 4] = 0xabcde401;
    readonly = true;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_BUS);
    readonly = false;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0xabcdffff);
    ram[page] = 0xfffff002;
    m060_flush(&m, 1, 0, 0, 0);
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0xabcdffff);
    m060_flush(&m, 1, 1, 0, 0);
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_BUS);
    m.tcr |= 0x2000;
    ram[page] = 0x10001;
    assert(!m060_translate(&m, va, 0, 0, 0, &pa) && pa == 0x11fff);
    ram[page] = 0;
    assert(m060_translate(&m, va, 0, 0, 0, &pa) == M060_PAGE);
    puts("68060 software table walk, permission and ATC checks passed");
}
