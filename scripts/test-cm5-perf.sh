#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
bash scripts/test-emu68-upstream.sh
if [ "$(uname -sm)" = "Darwin arm64" ]; then
    bash scripts/test-emu68-chain.sh
    bash scripts/test-emu68-chain.sh -DCM5_68060 -DCM5_STRICT_FP
    bash scripts/test-emu68-chain.sh -DCM5_68060 -DCM5_STRICT_FP -DCM5_060_HYBRID \
        -DCM5_RELAXED_FP64 -DCM5_FP_LOOP_JOIN -DCM5_FP_LINK
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror tests/test_cm5_mmc.c -o "$tmp/mmc"
"$tmp/mmc"
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror tests/test_cm5_ram.c -o "$tmp/ram"
"$tmp/ram"
python3 -B tests/test_cm5_serial.py
scripts/test-cm5-hid.sh
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror tests/test_cm5_integer.c -o "$tmp/integer"
"$tmp/integer"
for pixels in baseline vector scalar; do
    case "$pixels" in
        baseline) flags= ;;
        vector) flags="-DCM5_VIDEO" ;;
        scalar) flags="-DCM5_VIDEO -DCM5_SCALAR" ;;
    esac
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror $flags tests/test_cm5_pixels.c -o "$tmp/pixels"
    "$tmp/pixels"
done
for mode in native scalar; do
    echo "Testing $mode"
    flags=
    if [ "$mode" = scalar ]; then flags=-DCM5_SCALAR; fi
    "${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror $flags tests/test_cm5_perf.c -o "$tmp/test"
    "$tmp/test"
done
cat > "$tmp/log" <<'LOG'
CM5 ms=1 incomplete
CM5 ms=1000 epochs=50 last=1 lru=2 hash=3 rom=4 verify=2 rejected=0 translate=1 frames=50 verify_us=1000 translate_us=500 display_us=5000 mips=100
CM5 ms=2000 epochs=100 last=2 lru=4 hash=6 rom=8 verify=4 rejected=0 translate=2 frames=100 verify_us=2000 translate_us=1000 display_us=10000 mips=250
LOG
scripts/cm5-report.py "$tmp/log" | grep -F '3.00s  200.00 MIPS  50.00 blits/s  100.0 us/blit'
scripts/cm5-report.py --skip 1 "$tmp/log" | grep -F '2.00s  250.00 MIPS'
scripts/test-benchmarks.sh "$@"
