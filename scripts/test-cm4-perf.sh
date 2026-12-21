#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
bash scripts/test-emu68-upstream.sh
if [ "$(uname -sm)" = "Darwin arm64" ]; then
    bash scripts/test-emu68-chain.sh
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -O2 -Wall -Wextra -Werror tests/test_cm4_perf.c -o "$tmp/test"
"$tmp/test"
cat > "$tmp/log" <<'LOG'
CM4 ms=1 incomplete
CM4 ms=1000 epochs=50 last=1 lru=2 hash=3 rom=4 verify=2 rejected=0 translate=1 frames=50 verify_us=1000 translate_us=500 display_us=5000 mips=100
CM4 ms=2000 epochs=100 last=2 lru=4 hash=6 rom=8 verify=4 rejected=0 translate=2 frames=100 verify_us=2000 translate_us=1000 display_us=10000 mips=250
LOG
scripts/cm4-report.py "$tmp/log" | grep -F '3.00s  200.00 MIPS  50.00 calls/s  100.0 us/call'
scripts/cm4-report.py --skip 1 "$tmp/log" | grep -F '2.00s  250.00 MIPS'
scripts/test-benchmarks.sh "$@"
