"""Parse Exec resource snapshots shared by the guest workloads."""
import re

FIELDS = ('chip', 'chip_max', 'fast', 'fast_max', 'libraries', 'library_opens',
          'devices', 'device_opens', 'resources', 'ports', 'ready', 'waiting', 'signals')


def snapshot(text):
    words = text.split()
    values = words[:len(FIELDS)]
    if len(values) != len(FIELDS) or any(not re.fullmatch('[0-9a-f]{8}', w) for w in values):
        raise ValueError('invalid meter fields')
    row = dict(zip(FIELDS, (int(w, 16) for w in values)))
    libs = {}
    for field in words[len(FIELDS):]:
        name, _, count = field.rpartition('=')
        if not name or name in libs or not re.fullmatch('[0-9a-f]{8}', count):
            raise ValueError('bad library entry '+field)
        libs[name] = int(count, 16)
    if not libs or row['libraries'] != len(libs) or row['library_opens'] != sum(libs.values()):
        raise ValueError('incomplete library list')
    for kind in ('chip', 'fast'):
        gap = row[kind] - row[kind+'_max']
        if gap < 0:
            raise ValueError('impossible largest block')
        row[kind+'_outside_largest'] = gap
    return dict(row, opens=libs)


def delta(a, b):
    return {k: b.get(k, 0)-a.get(k, 0) for k in sorted(a.keys() | b.keys())
            if k != 'opens' and b.get(k, 0) != a.get(k, 0)}
