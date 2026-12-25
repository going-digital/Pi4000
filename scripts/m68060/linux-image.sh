#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
cd "$(dirname "$0")/../.."
out=${1:?supply host build directory}
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
cp "$out"/{host,ref.bin} "$root/"
vasmm68k_mot -quiet -m68060 -DFAULT060 -DRAW -Fbin -o "$out/fault.bin" tests/cm5_reference.s
cp "$out/fault.bin" "$root/"
zig cc -target aarch64-linux-musl -mcpu=cortex_a53 -Os -static -s scripts/m68060/linux-init.c -o "$root/init"
files=(init host ref.bin fault.bin)
if [[ ${CM5_060_HYBRID:-OFF} == ON ]]; then
    touch "$root/hybrid"
    files+=(hybrid)
fi
if [[ -n ${2:-} ]]; then
    cp "$2"/{kick.ppm,wb.ppm} "$root/"
    cp "$M68060_ROM" "$root/kick.rom"
    cp "$M68060_ADF" "$root/wb.adf"
    files+=(kick.ppm wb.ppm kick.rom wb.adf)
fi
umask 077
(cd "$root" && printf '%s\n' "${files[@]}" | cpio -o -H newc) > "$out/initramfs"
