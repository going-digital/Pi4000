#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
case $(uname) in
    Darwin) ld=-Wl,-dead_strip ;;
    *) ld=-Wl,--gc-sections ;;
esac
for mode in DEFAULT CM5_68060 CM5_060_HYBRID PI4000_LAB; do
    "${CC:-cc}" -O2 -ffunction-sections -fdata-sections -DBM_CFG_HOST_TEST -DBCM2712 -D"$mode" \
        -Imachine/arm tests/test_machine_profiles.c "$ld" -o "$tmp/profiles"
    "$tmp/profiles"
done
"${CC:-cc}" -O2 -DFRF_VIRTUAL_AGA -Imachine/core/include tests/test_profile_chipset.c \
    machine/core/src/*.c -o "$tmp/chipset"
"$tmp/chipset"
if [ "$(uname -sm)" = "Darwin arm64" ]; then
    # The real OSD uses ARM counters. Unused hardware entry points remain
    # unresolved and will fault if a test ever invokes them.
    touch "$tmp/mmu.h"
    "${CC:-cc}" -O2 -DBCM2712 -DBM_CFG_HOST_TEST -Dmain=profile_test_main \
        -Imachine/arm -c tests/test_machine_profiles.c -o "$tmp/config.o"
    "${CC:-cc}" -O2 -DBCM2712 -DFRF_VIRTUAL_AGA -Imachine/core/include \
        -Imachine/arm -I"$tmp" -Itools/tests/stub -c tests/test_profile_menu.c -o "$tmp/menu.o"
    "${CC:-cc}" -Wl,-dead_strip,-undefined,dynamic_lookup "$tmp/menu.o" "$tmp/config.o" -o "$tmp/menu"
    "$tmp/menu" "${MENU_PREVIEW:-$tmp/preview.ppm}"
fi
python3 -B tests/test_cpu_pack.py
