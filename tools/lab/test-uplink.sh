#!/bin/bash
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
pkg-config --atleast-version=4.9.0 slirp
cc -Wall -Wextra -Werror -O2 mac.c uplink_test.c $(pkg-config --cflags --libs slirp) -o "$tmp/test"
"$tmp/test"
