#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
[ "$(uname -sm)" = "Darwin arm64" ] || { echo "Requires Apple silicon and Clang" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
emu=machine/Emu68
testdir=scripts/m68060
for model in 68040 68060; do
    flags=(-O2 -std=gnu2x -I"$emu/include" -I"$emu/src" -D_REGLOCK_H)
    if [ "$model" = 68060 ]; then flags+=(-DCM5_68060=1); fi
    clang "${flags[@]}" -Wl,-dead_strip "$testdir/emit.c" "$emu/src/aarch64/RegisterAllocator64.c" -o "$tmp/emit"
    "$tmp/emit" >"$tmp/blocks.s"
    clang "${flags[@]}" "$testdir/check.c" "$testdir/run.S" "$tmp/blocks.s" -o "$tmp/check$model"
done
for ((i=0; i<${M68060_RUNS:-1}; i++)); do
    for model in 68040 68060; do
        echo "$model"
        "$tmp/check$model"
    done
done
