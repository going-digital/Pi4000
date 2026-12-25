#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
cd "$(dirname "$0")"
out=${1:?absolute new staging directory}
[[ "$out" == /* && ! -e "$out" ]]
mkdir -p "$out/FlashBackup"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
zig build-obj sha.zig -target aarch64-linux-musl -mcpu=baseline -O ReleaseSmall -femit-bin="$tmp/sha.o"
zig cc -target aarch64-linux-musl -Os -static -s -Wall -Wextra -Werror image.c "$tmp/sha.o" -o "$out/FlashBackup/image"
cp backup "$out/"
cp README.md verify.py analyse.py "$out/FlashBackup/"

app="$out/Pandory/.Apps/FlashBackup"
mkdir -p "$app" "$tmp/root"
cp "$out/FlashBackup/image" "$tmp/root/AppRun.bin"
printf '%s\n' '#!/bin/sh' 'exec "$APPDIR/AppRun.bin" "${1:-image}"' >"$tmp/root/AppRun"
chmod 755 "$tmp/root" "$tmp/root/AppRun" "$tmp/root/AppRun.bin"
echo 'runtime=pandory-gcc10-v1' > "$tmp/root/app.conf"
mksquashfs "$tmp/root" "$app/FlashBackup.app" -noappend -all-root -no-xattrs -comp xz -processors 2 -no-progress
unsquashfs -no-progress -processors 2 -d "$tmp/check" "$app/FlashBackup.app"
diff -qr "$tmp/root" "$tmp/check"
