#!/bin/sh
# Host tests always run. The Mac regression also requires local Amiga media.
set -eu
cd "$(dirname "$0")/.."
python3 -B benchmarks/test_suite.py
if [ "$#" -eq 0 ]; then exit 0; fi
if [ "$#" -eq 6 ] && [ "$1" = "--demos" ]; then
    python3 -B benchmarks/test_avcheck.py
    mkdir -p "$(dirname "$6")"
    mkdir "$6"
    rc=0
    python3 -B benchmarks/copperline.py state --av --adf "$4" --rom "$5" --out "$6/state" || rc=1
    for job in silk ocean star rift; do
        python3 -B benchmarks/copperline.py "$job" --av --boot "$2" --rom "$3" --out "$6/$job" || rc=1
    done
    exit "$rc"
fi
if [ "$#" -ne 4 ] || [ "$1" != "--copperline" ]; then
    echo "Usage: $0 [--copperline BenchBoot Kickstart.rom new-results-dir]" >&2
    echo "       $0 --demos BenchBoot A1200.rom state.adf A500.rom new-results-dir" >&2
    exit 2
fi
python3 -B benchmarks/copperline.py flow --boot "$2" --rom "$3" --out "$4/flow" --mhz 25 --seconds 30
python3 -B benchmarks/copperline.py doom --boot "$2" --rom "$3" --out "$4/doom"
