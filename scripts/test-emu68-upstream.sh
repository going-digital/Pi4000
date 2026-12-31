#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
emu=machine/Emu68
# Exercise the production verifier with instrumented memory and allocator callbacks.
sed -n '/^struct M68KTranslationUnit \*M68K_VerifyUnit.*(struct M68KTranslationUnit \*unit)/,/^}/p' \
    "$emu/src/M68k_Translator.c" > "$out/verify.inc"
"${CC:-cc}" -O2 -std=c11 -Wall -Wextra -Werror -I"$emu/include" -I"$out" \
    tests/test_emu68_upstream.c -o "$out/check"
"$out/check"

# Optional Apple Silicon run using the paired cm5 checkout's test harness.
if [[ $# == 1 ]]; then
    suite=$(cd "$1" && pwd)
    mkdir "$out/host"
    ln -s "$PWD/machine" "$out/host/machine"
    ln -s "$suite/scripts" "$out/host/scripts"
    ln -s "$suite/tests" "$out/host/tests"
    (
        cd "$out/host"
        bash scripts/m68060/build-native.sh "$out/native" -O2 -std=gnu2x \
            -Imachine/Emu68/include -Imachine/Emu68/src -D_REGLOCK_H \
            -I"$suite/machine/Emu68/src"
    )
fi
