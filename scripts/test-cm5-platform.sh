#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Stub only the system-register operations, as in tools/tests/run_hd_test.sh.
sed 's/__asm__ volatile(/ASMSTUB(/' machine/arm/bm_hd.c > "$tmp/hd.c"
for mode in read write; do
    flags=
    if [ "$mode" = write ]; then flags=-DCM5_NVME_WRITES; fi
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -DCM5_VIDEO $flags \
        tests/cm5_platform.c -o "$tmp/check"
    "$tmp/check"
    "${CC:-cc}" -std=gnu11 -O2 -DCM5_NVME -DBM_FAT_HOST_TEST $flags \
        '-DASMSTUB(...)=((void)0)' -Itools/tests/stub -Imachine/arm \
        tests/cm5_platform.c tools/tests/sd_file.c machine/arm/bm_fat.c "$tmp/hd.c" \
        -o "$tmp/guest"
    "$tmp/guest"
done
PYTHONPATH=tools/lab python3 -B - <<'PY'
from platform_check import timing
a = dict(ms=0xfffffff0,frames=0xfffffff0,samples=0xfffffff0)
def elapsed(frames, samples):
    return dict(ms=19984,frames=frames-16,samples=samples-16)
assert timing(a,elapsed(1000,558560),27928,False)['fps']==50
assert timing(a,elapsed(1200,558560),27928,True)['fps']==60
for wrong in [elapsed(1200,558560),elapsed(1000,559560)]:
    try:
        timing(a,wrong,27928,False)
    except RuntimeError:
        continue
    raise AssertionError('Bad guest timing accepted')
print('PAL, NTSC, counter wrap, wrong standard and mixer drift checks passed')
PY
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror tests/cm5_integrity.c machine/arm/bm_crypto.c -o "$tmp/integrity"
"$tmp/integrity"
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror -DCM5_VIDEO -DCM5_NVME_CHECK \
    tests/cm5_platform.c machine/arm/bm_crypto.c -o "$tmp/fixture"
"$tmp/fixture"
