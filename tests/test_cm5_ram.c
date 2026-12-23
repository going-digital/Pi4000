/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdint.h>
struct MemoryBlock { uintptr_t mb_Base, mb_Size; };
#include "../machine/Emu68/include/m060_ram.h"

static unsigned calls;
static bool allow;
static bool probe(uint32_t addr, bool write)
{
    ++calls;
    return allow && (!write || addr >= 0x50000000);
}

static void check_probes(void)
{
    struct m060_probes cache = {0};
    allow = true;
    assert(m060_probe_cached(&cache, 0, 0x1000000, false, probe));
    assert(m060_probe_cached(&cache, 0, 0x1000fff, false, probe));
    assert(calls == 1);
    assert(!m060_probe_cached(&cache, 0, 0x1000000, true, probe));
    assert(m060_probe_cached(&cache, 0, 0x50000000, true, probe));
    assert(m060_probe_cached(&cache, 0, 0x50000004, true, probe));
    assert(calls == 3);
    allow = false;
    assert(!m060_probe_cached(&cache, 0, 0x1001000, false, probe));
    assert(!m060_probe_cached(&cache, 0, 0x1040000, false, probe));
    assert(!m060_probe_cached(&cache, 1, 0x1000000, false, probe));
    assert(!m060_probe_cached(&cache, 1, 0x50000000, true, probe));
    assert(calls == 7);
    allow = true;
    assert(m060_probe_cached(&cache, 1, 0x50000000, true, probe));
    assert(calls == 8);
}

int main(void)
{
    check_probes();
    /* IO Board D0 with 128 MiB Z3. Exec traverses a header at $50000000. */
    const struct MemoryBlock ram[] = {
        {0x01000000, 0x3a800000}, {0x42000000, 0x2f600000}, {0, 0}
    };
    struct m060_probes tags={0};
    allow=true;
    assert(m060_probe_cached(&tags,2,0x50000000,true,probe));
    assert(!m060_resident_read(&tags,ram,2,0x50000000,4));
    assert(m060_probe_cached(&tags,2,0x50000000,false,probe));
    assert(m060_resident_read(&tags,ram,2,0x50000ffc,4));
    assert(m060_resident_read(&tags,ram,2,0x50000ffe,2));
    assert(!m060_resident_read(&tags,ram,2,0x50000ffe,4));
    assert(!m060_resident_read(&tags,ram,3,0x50000000,4));
    assert(!m060_resident_read(&tags,ram,2,0x50040000,4));
    assert(m060_probe_cached(&tags,2,0x40000000,false,probe));
    assert(!m060_resident_read(&tags,ram,2,0x40000000,4));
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
