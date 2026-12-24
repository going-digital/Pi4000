#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Run only with the bundled, trusted regression fixtures.
set -eu
cd "$(dirname "$0")"
for mode in ref fault; do
    actual=$(./host "$mode" "$mode.bin")
    expected=$(cat "$mode.txt")
    if [ "$actual" != "$expected" ]; then
        echo "$mode differs from the Mac regression" >&2
        printf '%s\n' "$actual" >&2
        exit 1
    fi
    echo "$mode matched"
done
for link in direct dispatch chain; do
    echo "Checking $link"
    M68060_LINK=$link ./host blocks
done
echo "SM06 PASS"
