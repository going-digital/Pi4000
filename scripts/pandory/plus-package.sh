#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
build=$1
out=$2
test ! -e "$out"
tr -d '\r' < "$build/serial.log" | grep -Fx '68060 Hybrid (no MMU)'
grep -q 'END resident-test status=0' "$build/serial.log"
grep -q 'SM06 PASS' "$build/serial.log"
grep -q 'END io-test status=0' "$build/serial.log"
grep -q 'END Workbench pixel match' "$build/serial.log"
file "$build/host" | grep -q 'statically linked'
mkdir "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/root"
cp "$build/host" "$tmp/root/"
cp "$(dirname "$0")/PlusRun" "$tmp/root/AppRun"
chmod 755 "$tmp/root" "$tmp/root/host" "$tmp/root/AppRun"
echo runtime=pandory-gcc10-v1 > "$tmp/root/app.conf"
for slot in SyncTERM OpenCubic; do
    mode=live
    if [ "$slot" = OpenCubic ]; then mode=bench; fi
    echo "$mode" >"$tmp/root/mode"
    path="$out/Pandory/.Apps/$slot"
    mkdir -p "$path"
    mksquashfs "$tmp/root" "$path/$slot.app" -noappend -all-root -no-xattrs -comp xz -processors 2 -no-progress
    unsquashfs -no-progress -processors 2 -d "$tmp/$slot" "$path/$slot.app"
    diff -qr "$tmp/root" "$tmp/$slot"
done
