// SPDX-License-Identifier: MIT
#include <assert.h>
#include "../machine/arm/cm5_watch.h"
int main(void)
{
    struct cm5_watch w = {0};
    uint32_t t = UINT32_MAX - 200;
    assert(cm5_feed_due(&w,t,0,1));
    assert(!cm5_feed_due(&w,t+999,50,1));
    assert(cm5_feed_due(&w,t+1000,50,1));
    assert(!cm5_feed_due(&w,t+4000,50,1));
    w.contact = t+4000;
    assert(cm5_feed_due(&w,t+92000,99,1));
    assert(!cm5_feed_due(&w,t+94000,100,1));
    w.contact = t+95000;
    assert(!cm5_feed_due(&w,t+95000,101,1));
    struct cm5_watch recovery = {0};
    assert(cm5_feed_due(&recovery,0,0,0));
    assert(cm5_feed_due(&recovery,100000,5000,0));
}
