// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
struct cm5_watch {
    uint32_t contact, last_feed, frame;
    int started, expired;
};

// Hardware covers a stalled worker. A stuck display or lost trial lease
// must also stop feeding, even if the network worker itself is healthy.
static inline int cm5_feed_due(struct cm5_watch *w, uint32_t now, uint32_t frame, int trial)
{
    if (!w->started) {
        w->started = 1;
        w->contact = now;
    } else {
        if (trial && now - w->contact >= 90000) w->expired = 1;
        if (w->expired || now - w->last_feed < 1000 || frame == w->frame) return 0;
    }
    w->frame = frame;
    w->last_feed = now;
    return 1;
}
