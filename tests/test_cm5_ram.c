/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdint.h>
struct MemoryBlock { uintptr_t mb_Base, mb_Size; };
#include "../machine/Emu68/include/m060_ram.h"

int main(void)
{
    /* IO Board D0 with 128 MiB Z3. Exec traverses a header at $50000000. */
    const struct MemoryBlock ram[] = {
        {0x01000000, 0x3a800000}, {0x42000000, 0x2f600000}, {0, 0}
    };
    assert(!m060_system_ram(0, 0x50000000));
    assert(!m060_system_ram(ram, 0x00ffffff));
    assert(m060_system_ram(ram, 0x01000000));
    assert(m060_system_ram(ram, 0x30000004));
    assert(m060_system_ram(ram, 0x3b7fffff));
    assert(!m060_system_ram(ram, 0x3b800000));
    assert(!m060_system_ram(ram, 0x40000000));
    assert(m060_system_ram(ram, 0x50000000));
    assert(m060_system_ram(ram, 0x715fffff));
    assert(!m060_system_ram(ram, 0x71600000));
    assert(!m060_system_ram(ram, 0xf2000000));
}
