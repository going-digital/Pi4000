#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
cd "$(dirname "$0")/../.."
[[ $(uname -sm) = "Darwin arm64" ]]
cc=(clang)
link=(-Wl,-dead_strip)
case ${EMU_HOST_TARGET:-darwin} in
    darwin) ;;
    linux)
        [[ ${PI4000_LAB:-OFF} != ON ]] || { echo "Linux lab networking unavailable" >&2; exit 2; }
        cc=(zig cc -target aarch64-linux-musl -mcpu=cortex_a53 -static -UNDEBUG -ffunction-sections -fdata-sections)
        link=(-Wl,--gc-sections)
        ;;
    *) echo "Unknown EMU_HOST_TARGET" >&2; exit 2 ;;
esac
out=${1:?supply an output directory}
src=machine/Emu68/src
testdir=scripts/m68060
mkdir -p "$out/math"
M68060_AUDIT="$out" bash scripts/m68060/decode.sh "$out" >&2
. "$testdir/darwin.sh"
# Keep native.c fail-stop stubs instead of privileged ARM cache routines.
sed -i '' '/^void .*__clear_entire_dcache(void)/,/^}/d; /^void .*__invalidate_entire_dcache(void)/,/^}/d' "$out/linef.c"
# Use the kernel Line-A emitter without its physical RAM diagnostic dump.
sed -n '/^uint32_t EMIT_lineA(/,/EMIT_FlushPC(ctx);/p; /^    EMIT_Exception(ctx, VECTOR_LINE_A, 0);/,/^}/p' \
    "$src/M68k_Translator.c" >"$out/lineA.inc"
for line in 8 9 B C D; do
    sed -E 's/^(static )?uint32_t ([a-zA-Z0-9_]+) *\(.*alias\("([^"]+)"\).*/#define \2 \3/' "$src/M68k_LINE$line.c" >"$out/line$line.c"
done
sed -i '' 's/EMIT_MUL[SU]/EMIT_MUL_DIV/g' "$out/lineC.c"
sed -n '/^int M68K_GetINSNLength(/,/^}/p' "$src/M68k_SR.c" >>"$out/length.c"
sed -n '/^typedef uint32_t (\*SR_Check)/,/^};/p' "$src/M68k_SR.c" |
    sed 's/GetSR_Line6,/GetSR_def,/' >"$out/host-sr.inc"
vasmm68k_mot -quiet -m68060 -DRAW -Fbin -o "$out/ref.bin" tests/cm5_reference.s
if [[ ${CM5_060_HYBRID:-OFF} == ON ]]; then
    vasmm68k_mot -quiet -m68060 -Fbin -DHOST_SPEED -DARM_CLOCK -o "$out/wall.bin" tests/cm5_speed.s
    (cd "$out" && xxd -i wall.bin >wall.inc)
fi
version=$(sed -n 's/^set(PROJECT_VERSION \(.*\))$/\1/p' machine/Emu68/CMakeLists.txt)
test -n "$version"
flags=("-DTHEA_VERSION=\"$version\"" -Imachine/core/include -O2 -std=gnu2x -Imachine/Emu68/include -I"$src" -I"$out" -D_REGLOCK_H -DCM5_68060=1 -DCM5_STRICT_FP=1 -DCM5_MMU_NATIVE=1 -DEMU_HOST -DEMU68_CHAIN=1)
[[ ${CM5_060_HYBRID:-OFF} != ON ]] || flags+=(-DCM5_060_HYBRID=1 -DHOST_FAST_FPU=1)
# The hosted machine has a real DF0 even when its drive is empty.
"${cc[@]}" -O2 -DFRF_VIRTUAL_AGA -Imachine/core/include -c machine/core/src/disk.c -o "$out/disk.o"
# Time scanline rendering separately without changing the bare-metal core.
"${cc[@]}" -O2 -DFRF_VIRTUAL_AGA -Dpf_finish_line=host_finish_line -Imachine/core/include -c machine/core/src/custom.c -o "$out/custom.o"
"${cc[@]}" -O2 -c "$testdir/host-samples.c" -o "$out/samples.o"
for unit in audio blitter copper playfield sprites; do
    "${cc[@]}" -O2 -Imachine/core/include -c "machine/core/src/$unit.c" -o "$out/$unit.o"
done
"${cc[@]}" -c "$testdir/host.S" -o "$out/bridge.o"
"${cc[@]}" -c "$src/aarch64/m060_gateway.S" -o "$out/gateway.o"
lab=()
if [[ ${EMU_HOST_TARGET:-darwin} == linux ]]; then
    python3 "$testdir/keyboard-fixtures.py" > "$out/keyboard-fixtures.inc"
    "${cc[@]}" -O2 -Wall -Wextra -Werror -I"$out" -Imachine/core/include -c "$testdir/linux-io.c" -o "$out/linux-io.o"
    lab+=("$out/linux-io.o")
fi
if [[ ${PI4000_LAB:-OFF} == ON ]]; then
    pkg-config --atleast-version=4.9.0 slirp
    for file in machine/arm/{lab,bm_crypto}.c tools/lab/{mac,loop}.c; do
        obj="$out/$(basename "$file").o"
        "${cc[@]}" -O2 -Wall -Wextra -DLAB_BUILD="\"$(git rev-parse --short HEAD)\"" $(pkg-config --cflags slirp) -c "$file" -o "$obj"
        lab+=("$obj")
    done
    lab+=(-DPI4000_LAB $(pkg-config --libs slirp))
fi
"${cc[@]}" -fno-builtin "${flags[@]}" -include "$testdir/native.h" "${link[@]}" ${lab[@]+"${lab[@]}"} \
    "$testdir/host.c" machine/arm/cm5_guest.c "$out"/{line0,linee,line8,line9,lineB,lineC,lineD,muldiv,linef,length}.c \
    "$src"/M68k_{LINE4,LINE5,EA,MOVE,CC,Exception}.c \
    "$src"/m060_{arm,mmu,runtime,precision}.c "$src"/math/{96bit,m060_real}.c \
    "$src/aarch64/RegisterAllocator64.c" "$out"/{audio,blitter,copper,custom,disk,playfield,sprites,samples}.o "$out/bridge.o" "$out/gateway.o" -o "$out/host"
