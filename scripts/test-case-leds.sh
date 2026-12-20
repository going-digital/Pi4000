#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/test"; rmdir "$tmp"' EXIT
for target in BCM2711 BCM2712; do
    "${CC:-cc}" -std=c11 -O2 -D"$target" -DFRF_VIRTUAL_AGA -DTHEA1200PLUS_LEDS \
        -Imachine/core/include tests/test_case_leds.c machine/core/src/disk.c -o "$tmp/test"
    echo "$target"
    "$tmp/test"
done
