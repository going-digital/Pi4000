#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
cd "$(dirname "$0")/../.."
build=${1:?Linux host build}
out=${2:?new staging directory}
test ! -e "$out"
src=scripts/pandory
app="$out/Pandory/.Apps/EmuLab/EmuLab.app"
lab="$out/Emu68/Lab"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "${app%/*}" "$lab" "$tmp/root"
cp "$src/diag" "$out/"
cp "$src/keys.txt" "$lab/"
cp "$src/EmuLab.md" "$lab/"
zig cc -target aarch64-linux-musl -Os -static -s -Wall -Wextra -Werror "$src/probe.c" -o "$lab/probe"
cp "$src/LabRun" "$tmp/root/AppRun"
cp "$build/host" "$tmp/root/host"
echo 'runtime=pandory-gcc10-v1' > "$tmp/root/app.conf"
chmod 755 "$tmp/root" "$tmp/root/AppRun" "$tmp/root/host"
chmod 644 "$tmp/root/app.conf"
mksquashfs "$tmp/root" "$app" -noappend -all-root -no-xattrs -comp xz -b 131072 -processors 2 -no-progress
unsquashfs -no-progress -processors 2 -d "$tmp/check" "$app"
diff -qr "$tmp/root" "$tmp/check"
test -x "$tmp/check/AppRun"
