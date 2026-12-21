#!/bin/bash
# Exercise the production opcode tables and length routines without
# linking the bare-metal emitters. Only the presence of a handler matters.
set -euo pipefail
out=$1
src=machine/Emu68/src
{
    sed -n '/^uint8_t SR_GetEALength(/,/^}/p; /^int M68K_Get.*Length(/,/^}/p' "$src/M68k_SR.c"
    for line in 0 4 5 6 8 9 B C D E; do
        sed -n '/^static struct OpcodeDef InsnTable/,/^};/p; /^int M68K_GetLine.*Length(/,/^}/p' "$src/M68k_LINE$line.c" |
            sed -E "s/InsnTable/Table$line/g; s/EMIT_[[:alnum:]_]+,/(EMIT_Function)1,/g"
    done
} > "$out/decode.inc"
clang -O2 -std=gnu2x -D_REGLOCK_H -DCM5_68060=1 -I"$src/../include" -I"$src" -I"$out" scripts/m68060/decode.c -o "$out/decode"
clang -O2 -std=gnu2x -D_REGLOCK_H -I"$src/../include" -I"$src" -I"$out" scripts/m68060/decode.c -o "$out/decode040"
"$out/decode040" > "$out/lengths040"
"$out/decode" > "$out/lengths"
python3 -B scripts/m68060/opcodes.py "$out/lengths" "$out/lengths040"
