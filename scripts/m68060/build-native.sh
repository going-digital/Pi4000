#!/bin/bash
# Invoked by test-m68060.sh. Temporary translations accommodate Mach-O
# (no ELF alias attribute) and clang's inline asm constraint checks.
set -eu
out=$1
shift
src=machine/Emu68/src
testdir=scripts/m68060
mkdir -p "$out/math"
. "$testdir/darwin.sh"
for line in 6 9 B D; do
    sed -E 's/^(static )?uint32_t ([a-zA-Z0-9_]+) *\(.*alias\("([^"]+)"\).*/#define \2 \3/' "$src/M68k_LINE$line.c" >"$out/line$line.c"
done
python3 -B "$testdir/fp-chains.py" > "$out/fp-chains.inc"
python3 -B "$testdir/differential.py" --generate > "$out/diff_ops.h"
clang -fno-builtin "$@" -I"$out" -include "$testdir/native.h" -Wl,-dead_strip \
    "$testdir/native.c" "$out"/{line0,linee,line6,line9,lineB,lineD,muldiv,linef,length}.c \
    "$src"/M68k_{LINE4,LINE5,EA,MOVE,CC,Exception}.c "$src/aarch64/RegisterAllocator64.c" -o "$out/gen"
vasmm68k_mot -quiet -m68020 -m68881 -Fbin -o "$out/ops.bin" tests/cm5_fp_opcodes.s
"$out/gen" "$out/ops.bin" > "$out/code.s"
mmu=()
if [[ " $* " == *" -DCM5_68060="* ]]; then
    # Exercise the production MOVE length decoder on translated pages.
    sed -n '/^uint8_t SR_GetEALength(/,/^}/p; /^int M68K_GetMoveLength(/,/^}/p; /^int M68K_GetLineFLength(/,/^}/p' \
        "$src/M68k_SR.c" > "$out/move-length.inc"
    mmu=(-DCM5_MMU_NATIVE=1 "$src"/m060_{arm,mmu,runtime}.c "$src/aarch64/m060_gateway.S")
fi
if [[ " $* " == *" -DCM5_STRICT_FP="* ]]; then
    mmu+=("$src/m060_precision.c" "$src/math/m060_real.c")
fi
clang "$@" -I"$out" "${mmu[@]}" "$testdir/regress.c" "$testdir/native.S" "$src/math/96bit.c" "$out/code.s" -o "$out/run"
"$out/run"
