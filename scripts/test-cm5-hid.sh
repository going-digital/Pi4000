#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
usb=machine/Emu68/src/frf_usb
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -O2 -Imachine/arm \
    -I"$usb/native" -I"$usb/tinyusb" tests/test_cm5_hid.c \
    "$usb/native/frf_native_keyboard.c" "$usb/tinyusb/frf_r19_hid_descriptor.c" \
    -o "$tmp/input"
"$tmp/input"
