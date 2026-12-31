// SPDX-License-Identifier: MIT
#include <assert.h>
#include "../machine/arm/cm5_overlay.h"

int main(void)
{
    uint8_t buf[1024];
    memset(buf, 17, sizeof buf);
    assert(!bench_lookup(0, 0));
    assert(!bench_write(0, 2, buf));
    for (unsigned i=2; i<BENCH_SECTORS; ++i)
        assert(!bench_write(i, 1, buf));
    assert(bench_used==BENCH_SECTORS);
    memset(buf, 42, sizeof buf);
    // No partial update when the last sector would exceed capacity.
    assert(bench_write(BENCH_SECTORS-1, 2, buf));
    assert(*bench_lookup(BENCH_SECTORS-1,0)==17);
    assert(!bench_lookup(BENCH_SECTORS,0));
    assert(!bench_write(0, 2, buf));
    assert(!memcmp(bench_lookup(1,0),buf,512));
    assert(*bench_lookup(2,0)==17);
    return 0;
}
