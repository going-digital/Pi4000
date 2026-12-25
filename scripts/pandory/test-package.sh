#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Build the disposable guest from an allowlist. No disks or network attached.
set -euo pipefail
usb=${1:?USB staging root}
log=${2:?new serial log path}
[[ ! -e "$log" ]] || exit 2
: "${IMAGE:?ARM64 Image}" "${BUSYBOX:?static AArch64 BusyBox}" "${MODLOOP:?matching Alpine modloop}"
: "${PANDORY_FS:?publisher runtime}" "${KICK31:?official Kickstart 40.68}"
umask 077
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
root=$tmp/root
app=Pandory/.Apps/Emu68/Emu68.app
mkdir -p "$root"/{bin,dev,proc,sys,app,usb/Emu68,usb/THEA1200/Kickstarts,usb/Pandory/.Apps/Emu68}
if [[ -f "$usb/Pandory/.Apps/SyncTERM/SyncTERM.app" ]]; then
    for slot in SyncTERM OpenCubic; do
        mkdir -p "$root/usb/Pandory/.Apps/$slot"
        cp "$usb/Pandory/.Apps/$slot/$slot.app" "$root/usb/Pandory/.Apps/$slot/"
    done
    mkdir "$root/usb/Emu68/Bench"
    if [[ -s "$usb/Emu68/Bench/santa.payload" ]]; then
        cp "$usb"/Emu68/Bench/santa.{adf,payload} "$root/usb/Emu68/Bench/"
    fi
    cp "$usb/Emu68/Bench/sysinfo.adf" "$root/usb/Emu68/Bench/"
elif [[ -f "$usb/diag" ]]; then
    mkdir -p "$root/usb/"{Emu68/Lab,Pandory/.Apps/EmuLab}
    cp "$usb/diag" "$root/usb/"
    cp "$usb/Emu68/Lab/"{keys.txt,probe} "$root/usb/Emu68/Lab/"
    cp "$usb/Pandory/.Apps/EmuLab/EmuLab.app" "$root/usb/Pandory/.Apps/EmuLab/"
else
    cp "$usb/$app" "$root/usb/$app"
    cp "$usb/emu" "$root/usb/"
fi
cp "$BUSYBOX" "$root/bin/busybox"
cp "$KICK31" "$root/kick.rom"
if [[ -n ${M68060_ROM:-} ]]; then
    cp "$M68060_ROM" "$root/private.rom"
    cp "${M68060_ADF:?MacTest floppy}" "$root/private.adf"
fi
cp "$(dirname "$0")/test-init.sh" "$root/init"
7z x -so "$PANDORY_FS" bin/pandory-app >"$root/bin/pandory-app"
7z x -so "$MODLOOP" 'modules/*/kernel/fs/squashfs/squashfs.ko' >"$root/squashfs.ko"
7z x -so "$MODLOOP" 'modules/*/kernel/drivers/block/loop.ko' >"$root/loop.ko"
chmod 755 "$root/init" "$root/bin/"*
(cd "$root" && find . | cpio -o -H newc) >"$tmp/initramfs"
perl -e 'alarm 300; exec @ARGV' "${VFKIT:-vfkit}" --cpus 2 --memory 512 \
    --kernel "$IMAGE" --initrd "$tmp/initramfs" --kernel-cmdline 'console=hvc0 quiet panic=-1' \
    --device "virtio-serial,logFilePath=$log"
cat "$log"
grep -q '^SM11 PASS' "$log"
