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
(cd "$root" && printf '%s\n' init host ref.bin fault.bin | cpio -o -H newc) > "$out/initramfs"
