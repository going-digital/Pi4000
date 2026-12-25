#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
out=${1:?new output directory}
mode=${2:-hold}
flags=-UVM_TEST
case "$mode" in
    hold) ;;
    vm) flags=-DVM_TEST ;;
    *) exit 2 ;;
esac
mkdir "$out"
mkdir -p "$out/root"/{dev,sys}
zig cc -target aarch64-linux-musl -mcpu=baseline -static -Os -s -Wall -Wextra -Werror \
    "$flags" "$(dirname "$0")/init.c" -o "$out/root/init"
(cd "$out/root" && printf '%s\n' dev sys init | cpio -o -H newc) > "$out/initramfs"
if [[ $mode == vm ]]; then
    perl -e 'alarm 45; exec @ARGV' "${VFKIT:-vfkit}" --cpus 1 --memory 512 \
        --kernel "${IMAGE:?Linux arm64 VM kernel}" --initrd "$out/initramfs" \
        --kernel-cmdline 'console=hvc0 quiet panic=-1' \
        --device "virtio-serial,logFilePath=$out/serial.log"
    grep '^SM15 RAM inventory complete' "$out/serial.log"
fi
