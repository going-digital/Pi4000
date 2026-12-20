#!/bin/sh
# Host tests always run. The Mac regression also requires local Amiga media.
set -eu
cd "$(dirname "$0")/.."
python3 -B benchmarks/test_suite.py
if [ "$#" -eq 0 ]; then exit 0; fi
if [ "$#" -ne 4 ] || [ "$1" != "--copperline" ]; then
    echo "Usage: $0 [--copperline BenchBoot Kickstart.rom new-results-dir]" >&2
    exit 2
fi
python3 -B benchmarks/copperline.py flow --boot "$2" --rom "$3" --out "$4/flow" --mhz 25 --seconds 30
python3 -B benchmarks/copperline.py doom --boot "$2" --rom "$3" --out "$4/doom"
