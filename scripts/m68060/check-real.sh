#!/bin/bash
set -eu
src=machine/Emu68
out=$1
mpfr=${MPFR_PREFIX:-/opt/homebrew/opt/mpfr}
gmp=${GMP_PREFIX:-/opt/homebrew/opt/gmp}
for mode in arm integer; do
    flags=(-std=c11)
    if [[ $mode == integer ]]; then flags+=(-DM060_INTEGER_ONLY); fi
    clang -O2 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
        -I"$src/include" -I"$mpfr/include" -I"$gmp/include" -L"$mpfr/lib" -L"$gmp/lib" \
        "${flags[@]}" "$src/src/math/m060_real.c" scripts/m68060/real-mpfr.c -lmpfr -lgmp -o "$out/real-$mode"
    "$out/real-$mode"
done
