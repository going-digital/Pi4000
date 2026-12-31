#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
clang -Wall -Wextra -Werror -Imachine/Emu68/include scripts/m68060/test-info.c -o "$tmp/test-info"
"$tmp/test-info"
bash scripts/m68060/build-host.sh "$tmp"
# Reject truncated/oversized ROM banks before executing guest code.
python3 - "$tmp" <<'PYTHON'
from pathlib import Path
import subprocess
import sys

root = Path(sys.argv[1])
for size in (0, 31, 262143, 262145, 524287, 524289, 1048575, 1048577):
    (root/'bad.rom').write_bytes(bytes(size))
    result = subprocess.run([root/'host', 'rom', root/'bad.rom', root/'bad.ppm', '1'])
    if result.returncode != 2 or (root/'bad.ppm').exists():
        raise SystemExit(f'invalid ROM size {size} not rejected')
PYTHON
for mode in direct dispatch chain; do
    M68060_LINK=$mode "$tmp/host" blocks
done
vasmm68k_mot -quiet -m68060 -DFAULT060 -DRAW -Fbin -o "$tmp/fault.bin" tests/cm5_reference.s
vasmm68k_mot -quiet -m68060 -DFAULT060 -Fhunkexe -o "$tmp/Fault060" tests/cm5_reference.s
"$tmp/host" fault "$tmp/fault.bin" > "$tmp/fault.txt"
python3 -B benchmarks/fault060.py "$tmp/fault.txt"
"$tmp/host" ref "$tmp/ref.bin" > "$tmp/report"
python3 -B benchmarks/reference060.py compare tests/reference060-copperline.txt "$tmp/report"
echo "Reference060 functional fields passed"

# Optional pixel regressions for the specific local system in Host060.md.
check_frame() {
    local name=$1 expected=$2 frames=$3
    shift 3
    "$tmp/host" rom "$M68060_ROM" "$tmp/$name.ppm" "$frames" "$@"
    local actual
    actual=$(shasum -a 256 "$tmp/$name.ppm")
    [[ ${actual%% *} == "$expected" ]] || { echo "Unexpected $name frame $actual" >&2; exit 1; }
    echo "$name framebuffer passed"
}
if [[ -n ${M68060_ROM:-} ]]; then
    check_frame Kickstart 71ec59638cb3593f002308aa3c15b02bf1eae96e5f1b6d8c02e76ce5a019f297 310
fi
if [[ -n ${M68060_SYSTEM:-} ]]; then
    : "${M68060_ROM:?Set M68060_ROM for the Workbench test}"
    mkdir -p "$tmp/disk"/{C,Libs,S,L,Devs}
    cp "$M68060_SYSTEM"/C/{LoadWB,Assign,MakeDir,SetPatch} "$tmp/disk/C/"
    cp "$M68060_SYSTEM"/Libs/{workbench,icon,diskfont,asl}.library "$tmp/disk/Libs/"
    cat >"$tmp/disk/S/Startup-Sequence" <<'STARTUP'
FailAt 255
C:MakeDir RAM:ENV RAM:T
C:Assign ENV: RAM:ENV
C:Assign T: RAM:T
C:LoadWB
EndCLI >NIL:
STARTUP
    (cd "$tmp/disk" && xdftool "$tmp/wb.adf" create + format MacTest ffs + boot install \
        + write S + write Libs + write C + write L + write Devs)
    check_frame Workbench 8960596e29bcc8bce353e7cd85cf61219211be133185a4ca401e786055c6c1d4 1100 "$tmp/wb.adf"
fi
