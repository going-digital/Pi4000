#!/bin/sh
# Build a RAM-only USB boot directory. Does not access any disk device.
set -eu
stock=0
if [ "${1:-}" = --stock ]; then
    shift
    [ "$#" = 5 ] || { echo "Expected usbboot dtb new-directory kernel-stock.img stock.bin" >&2; exit 2; }
    stock=1
fi
if [ "$#" -lt 3 ] || [ "$#" -gt 5 ]; then
    echo "Usage: $0 usbboot-directory bcm2712-rpi-cm5-cm5io.dtb new-directory [512K-Kickstart.rom [DD.adf]]" >&2
    exit 2
fi
usb=$1
dtb=$2
out=$3
[ -f "$usb/firmware/bootfiles.bin" ] && [ -f "$dtb" ] || exit 2
command -v mformat >/dev/null
command -v mcopy >/dev/null
root=$(cd "$(dirname "$0")/.." && pwd)
if [ "$stock" = 1 ]; then
    kernel=$4
    [ -s "$kernel" ] || exit 2
    python3 "$root/scripts/m68000/cm5/media.py" --verify "$5"
else
    kernel="$root/work/build/Emu68-pi5.img"
    test_mode=ON
    if [ "$#" = 5 ]; then
        [ "$(wc -c < "$5")" -eq 901120 ] || exit 2
    fi
    if [ "$#" -ge 4 ]; then
        [ "$(wc -c < "$4")" -eq 524288 ] || exit 2
        test_mode=OFF
    fi
    PI=5 CM5_USB_SERIAL=ON CM5_STORAGE_RO=ON CM5_IO_TEST="$test_mode" CM5_PERF=ON \
        bash "$root/scripts/build-kernel.sh"
fi
mkdir "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp "$usb/firmware/bootfiles.bin" "$out/"
printf 'boot_ramdisk=1\nuart_2ndstage=1\n' >"$out/config.txt"
cp "$dtb" "$tmp/bcm2712-rpi-cm5-cm5io.dtb"
cp "$kernel" "$tmp/kernel8.img"
cat >"$tmp/config.txt" <<'CFG'
[all]
arm_64bit=1
enable_uart=1
disable_splash=1
disable_overscan=1
kernel=kernel8.img
kernel_address=0x80000
device_tree=bcm2712-rpi-cm5-cm5io.dtb
device_tree_address=0x18000000
CFG
echo 'dwc_otg.fiq_fix_enable=1 dwc_otg.speed=1' >"$tmp/cmdline.txt"
if [ "$stock" = 1 ]; then
    cp "$5" "$tmp/stock.bin"
    echo 'initramfs stock.bin 0x08000000' >>"$tmp/config.txt"
elif [ "$#" -ge 4 ]; then
    cp "$4" "$tmp/initramfs"
    if [ "$#" = 5 ]; then cat "$5" >>"$tmp/initramfs"; fi
    echo 'initramfs initramfs 0x10000000' >>"$tmp/config.txt"
fi
python3 - "$out/boot.img" <<'PY'
import struct, sys
with open(sys.argv[1],"xb") as f:
    f.truncate(32*1024*1024)
    f.seek(446)
    f.write(struct.pack("<B3sB3sII",128,b"\x00\x02\x00",14,b"\xfe\xff\xff",1,65535))
    f.seek(510)
    f.write(b"\x55\xaa")
PY
img=$out/boot.img@@512
mformat -i "$img" -H 1 -T 65535 -h 255 -s 63 -v PI4000TEST ::
mcopy -i "$img" "$tmp"/* ::
for f in "$tmp"/*; do mtype -i "$img" "::${f##*/}" | cmp - "$f"; done
echo "Verified RAM test image in $out"
