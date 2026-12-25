#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
usb=${1:?staging}
log=${2:?new serial log}
test ! -e "$log"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
root=$tmp/root
mkdir -p "$root"/{bin,dev,sys,proc,tmp,mnt,usb/FlashBackup}
src=$(dirname "$0")
zig build-obj "$src/sha.zig" -target aarch64-linux-musl -mcpu=baseline -O ReleaseSmall -femit-bin="$tmp/sha.o"
zig cc -target aarch64-linux-musl -UNDEBUG -Os -static -s -Wall -Wextra -Werror "$src/test-boot.c" "$tmp/sha.o" -o "$root/bin/test-boot"
if [[ -n ${FLASHBACKUP_HEADER:-} ]]; then
    test "$(wc -c < "$FLASHBACKUP_HEADER")" -eq 64
    cp "$FLASHBACKUP_HEADER" "$root/header.bin"
fi
if [[ -n ${FLASHBACKUP_BOOT1:-} ]]; then
    cp "$FLASHBACKUP_BOOT1" "$root/known.bin"
fi
cp "$usb/backup" "$root/usb/"
cp "$usb/FlashBackup/image" "$root/usb/FlashBackup/"
if [[ -n ${PANDORY_FS:-} ]]; then
    cp "$usb/Pandory/.Apps/FlashBackup/FlashBackup.app" "$root/usb/"
    7z x -so "$PANDORY_FS" bin/pandory-app > "$root/bin/pandory-app"
    chmod 755 "$root/bin/pandory-app"
    7z x -so "$MODLOOP" 'modules/*/kernel/fs/squashfs/squashfs.ko' >"$root/squashfs.ko"
fi
cp "$BUSYBOX" "$root/bin/busybox"
cp "$(dirname "$0")/test-init.sh" "$root/init"
7z x -so "$MODLOOP" 'modules/*/kernel/drivers/block/loop.ko' >"$root/loop.ko"
chmod 755 "$root/init" "$root/bin/busybox"
(cd "$root" && find . | cpio -o -H newc) >"$tmp/initramfs"
perl -e 'alarm 90; exec @ARGV' "${VFKIT:-vfkit}" --cpus 1 --memory 512 \
    --kernel "$IMAGE" --initrd "$tmp/initramfs" --kernel-cmdline 'console=hvc0 quiet panic=-1' \
    --device "virtio-serial,logFilePath=$log"
tail -12 "$log"
grep -q '^FlashBackup PASS' "$log"
