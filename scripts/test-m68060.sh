#!/bin/bash
set -eu
cd "$(dirname "$0")/.."
[ "$(uname -sm)" = "Darwin arm64" ] || { echo "Requires Apple silicon and Clang" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
emu=machine/Emu68
testdir=scripts/m68060
bash "$testdir/decode.sh" "$tmp"
for model in 68040 68060; do
    flags=(-O2 -std=gnu2x -I"$emu/include" -I"$emu/src" -D_REGLOCK_H)
    if [ "$model" = 68060 ]; then flags+=(-DCM5_68060=1); fi
    echo "Translated $model"
    bash "$testdir/build-native.sh" "$tmp/native$model" "${flags[@]}"
    clang "${flags[@]}" -Wl,-dead_strip "$testdir/emit.c" "$emu/src/aarch64/RegisterAllocator64.c" -o "$tmp/emit"
    "$tmp/emit" >"$tmp/blocks.s"
    clang "${flags[@]}" "$testdir/check.c" "$testdir/run.S" "$tmp/blocks.s" -o "$tmp/check$model"
done
diff_args=(--native "$tmp/native68060/run" --seed "${M68060_SEED:-68060}")
if [ "${M68060_MUSASHI:-0}" = 1 ]; then diff_args+=(--musashi); fi
if [ -n "${M68060_ROM:-}" ]; then
    diff_args+=(--rom "$M68060_ROM")
    if [ -n "${COPPERLINE:-}" ]; then diff_args+=(--app "$COPPERLINE"); fi
fi
python3 -B "$testdir/differential.py" "${diff_args[@]}"
echo "Translated 68060 fast FP"
bash "$testdir/build-native.sh" "$tmp/fast" "${flags[@]}" -DCM5_FAST_FP=1
echo "Translated Hybrid FP register spans"
bash "$testdir/build-native.sh" "$tmp/hybrid" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1
echo "Experimental Hybrid FP64 expressions"
bash "$testdir/build-native.sh" "$tmp/relaxed" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_RELAXED_FP64=1
echo "Experimental Hybrid mixed FP loop join"
bash "$testdir/build-native.sh" "$tmp/joined" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_RELAXED_FP64=1 -DCM5_FP_LOOP_JOIN=1
echo "Experimental Hybrid mixed FP sources"
bash "$testdir/build-native.sh" "$tmp/sources" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_RELAXED_FP64=1 -DCM5_FP_LOOP_JOIN=1 -DCM5_FP_MIXED_SOURCE=1
echo "Experimental Hybrid FP64 immediate offsets"
bash "$testdir/build-native.sh" "$tmp/offsets" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_RELAXED_FP64=1 -DCM5_FP_LOOP_JOIN=1 -DCM5_FP_MIXED_SOURCE=1 -DCM5_FP64_OFFSETS=1
if python3 -c 'import capstone' 2>/dev/null; then
    python3 -B "$testdir/orbit-cost.py" "$tmp/offsets/code.s"
fi
echo "Hybrid NEON independent pairs"
bash "$testdir/build-native.sh" "$tmp/pair" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_RELAXED_FP64=1 -DCM5_FP_LOOP_JOIN=1 -DCM5_FP_MIXED_SOURCE=1 -DCM5_FP64_OFFSETS=1 -DCM5_FP_PAIR=1
echo "Strict Hybrid register comparisons at block entry"
bash "$testdir/build-native.sh" "$tmp/strict-compare" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_JIT_REGISTER_FCMP=1
echo "Relaxed Hybrid register comparisons at block entry"
bash "$testdir/build-native.sh" "$tmp/compare" "${flags[@]}" -DCM5_STRICT_FP=1 -DCM5_060_HYBRID=1 -DCM5_RELAXED_FP64=1 -DCM5_FP_LOOP_JOIN=1 -DCM5_FP_MIXED_SOURCE=1 -DCM5_FP64_OFFSETS=1 -DCM5_FP_PAIR=1 -DCM5_JIT_REGISTER_FCMP=1
echo "Translated 68060 strict FP"
bash "$testdir/build-native.sh" "$tmp/strict" "${flags[@]}" -DCM5_STRICT_FP=1
python3 -B "$testdir/differential.py" --native "$tmp/strict/run" --fp-only --seed "${M68060_SEED:-68060}"
if [[ -f "${MPFR_PREFIX:-/opt/homebrew/opt/mpfr}/include/mpfr.h" && -f "${GMP_PREFIX:-/opt/homebrew/opt/gmp}/include/gmp.h" ]]; then
    bash "$testdir/check-real.sh" "$tmp"
else
    echo "Skipping optional MPFR comparison (install MPFR and GMP)" >&2
fi
for ((i=0; i<${M68060_RUNS:-1}; i++)); do
    for model in 68040 68060; do
        echo "$model"
        "$tmp/check$model"
    done
done
clang -O2 -DCM5_68060 -I"$emu/src" -dynamiclib "$testdir/round.c" "$emu/src/math/96bit.c" -o "$tmp/ext.dylib"
python3 -B "$testdir/extended.py" "$tmp/ext.dylib"
clang -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -I"$emu/include" "$emu/src/m060_mmu.c" "$testdir/mmu.c" -o "$tmp/mmu"
"$tmp/mmu"
clang -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -DCM5_CPU_TRIAL -DCM5_MMU_KERNEL -I"$emu/include" "$emu/src/m060_mmu.c" "$testdir/window.c" -o "$tmp/window"
"$tmp/window"
# Keep the throughput measurement independent of UBSan overhead.
clang -std=c11 -O3 -DM060_TIMING -I"$emu/include" "$emu/src/m060_mmu.c" "$testdir/mmu.c" -o "$tmp/mmu-opt"
"$tmp/mmu-opt" | grep 'ns/hit'
python3 -B benchmarks/test_cm5_cpu.py
python3 -B benchmarks/test_workloads060.py
python3 -B benchmarks/cm5_cpu.py prepare "$tmp/CPUTrial"
