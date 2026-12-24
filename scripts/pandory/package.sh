#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Package only the tested public outputs from test-linux.py.
set -euo pipefail
cd "$(dirname "$0")/../.."
build=${1:?verified Linux test output directory}
out=${2:?new USB staging directory}
src=scripts/pandory
test ! -e "$out" || { echo "Use a new staging directory" >&2; exit 2; }
grep -q 'SM06 PASS' "$build/serial.log"
grep -q 'END io-test status=0' "$build/serial.log"
file "$build/host" | grep -Eq 'ELF 64-bit LSB.*(aarch64|ARM64).*statically linked'
root=$(mktemp -d)
trap 'rm -rf "$root" "$root.check"' EXIT
cp "$build"/{host,ref.bin,ref.txt,fault.bin,fault.txt} "$root/"
cp "$src/AppRun" scripts/m68060/sm06.sh "$root/"
printf '%s\n' 'runtime=pandory-gcc10-v1' >"$root/app.conf"
chmod 755 "$root" "$root/host" "$root/AppRun"
chmod 644 "$root"/{*.txt,*.bin,app.conf,sm06.sh}
apps="$out/Pandory/.Apps/Emu68"
mkdir -p "$apps" "$out/Emu68"
cp "$src/emu" "$out/emu"
cp "$src/README.txt" "$out/Emu68/README.txt"
mksquashfs "$root" "$apps/Emu68.app" -noappend -all-root -no-xattrs -comp xz -b 131072 -processors 2 -no-progress
unsquashfs -no-progress -processors 2 -d "$root.check" "$apps/Emu68.app"
diff -qr "$root" "$root.check"
test -x "$root.check/AppRun" && test -x "$root.check/host"
