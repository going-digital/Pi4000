#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")"
# Absolute paths let users keep downloads, builds and reports outside Git.
if [[ $# != 2 || $1 != /* || $2 != /* ]]; then
    echo "usage: $0 /path/to/moira /path/to/new-output" >&2
    exit 2
fi
src=$1 out=$2
rev=$(sed -n 's/^set(MOIRA_REV \([a-f0-9]*\))$/\1/p' CMakeLists.txt)
[[ ${#rev} == 40 ]]
paths=(Moira Tests/Common Tests/ThirdParty/SingleStepTests/m68000)
mkdir "$out"
if [[ ! -e $src ]]; then
    mkdir "$src"
    git -C "$src" init -q
    git -C "$src" remote add origin https://github.com/dirkwhoffmann/Moira.git
    git -C "$src" sparse-checkout init --cone
    git -C "$src" sparse-checkout set "${paths[@]}"
    git -C "$src" fetch --depth=1 --filter=blob:none origin "$rev"
    git -C "$src" checkout -q --detach FETCH_HEAD
fi
[[ $(git -C "$src" rev-parse HEAD) == "$rev" ]] || { echo "expected Moira $rev" >&2; exit 2; }
git -C "$src" diff --quiet HEAD -- "${paths[@]}" || { echo "modified Moira inputs" >&2; exit 2; }
vectors=("$src"/Tests/ThirdParty/SingleStepTests/m68000/v1/*.json.bin)
[[ ${#vectors[@]} == 127 ]] || { echo "incomplete vector set" >&2; exit 2; }
cmake -S . -B "$out/build" -DMOIRA_DIR="$src" -DSST_REFERENCE=ON -DCMAKE_BUILD_TYPE=Release
cmake --build "$out/build" -j4
"$out/build/a500" --test
"$out/build/bus00" --trace >"$out/trace.csv"
"$out/build/vectors00" "${vectors[@]}" >"$out/results.csv"
awk -F, 'NR>1{n+=$2; bad+=$3} END{
    printf "%d groups, %d cases, %d mismatches\n", NR-1, n, bad
    exit !(NR==128 && n==317500 && !bad)
}' "$out/results.csv"
python3 -B negative.py "$out/build/vectors00" "$src/${paths[2]}/v1/NOP.json.bin"
