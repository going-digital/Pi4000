# SPDX-License-Identifier: MIT
"""WP145 fixed-size, big-endian scratch translation report."""
from statistics import median
from struct import unpack

FIELDS = ('direct_read', 'shadow_read', 'atc_read', 'flush_refill', 'denied_store')


def decode(data):
    if len(data) != 140:
        raise ValueError('Incomplete shadow report')
    status, hz, loads, edits, aborts, *ticks = unpack('!35I', data)
    if status:
        raise ValueError(f'Shadow check failed at stage or source line {status}, {aborts} aborts')
    if (hz < 1000000 or loads != 262144 or edits != 512 or
            aborts != 2*(2 + 3*edits) or min(ticks) == 0):
        raise ValueError('Invalid shadow timing or exception count')
    pages = {}
    for index, page in enumerate((4096, 8192)):
        samples = ticks[15*index:15*(index+1)]
        pages[str(page)] = {
            name: round(median(samples[i::5])*1e9/hz/(loads if i < 3 else edits), 3)
            for i, name in enumerate(FIELDS)}
    return dict(counter_hz=hz, loads=loads, edits=edits, aborts=aborts,
                median_ns=pages, ticks=ticks)


def counters(controller):
    reply = controller.request(12, 0, 146)
    if not reply or len(reply[2]) != 32:
        raise ValueError('Missing MMU activity counters')
    names = ('fetches', 'reads', 'writes', 'i_fills', 'd_fills', 'upgrades',
             'all_flushes', 'page_flushes')
    return dict(zip(names, unpack('!8I', reply[2])))
