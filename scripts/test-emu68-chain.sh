#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
src=machine/Emu68
sed -n '/^struct Entry {/,/^void LRU_MarkForVerify/{ /^void LRU_MarkForVerify/!p; }' "$src/src/ExecutionLoop.c" > "$out/lru.inc"
flags=(-O3 -std=gnu2x -DEMU68_CHAIN -D_REGLOCK_H -I"$src/include" -I"$out" "$@")
clang "${flags[@]}" -DGENERATE tests/test_emu68_chain.c -o "$out/gen"
"$out/gen" > "$out/chain.s"
clang "${flags[@]}" tests/test_emu68_chain.c "$out/chain.s" -o "$out/test"
"$out/test"
