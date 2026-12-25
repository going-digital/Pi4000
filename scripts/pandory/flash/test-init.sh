#!/bin/busybox sh
# SPDX-License-Identifier: MPL-2.0
# Disposable Linux VM only. No attached hardware or persistent disks.
[ "$$" = 1 ] || exit 2
set -eu
export PATH=/bin
trap 'echo "Stopping"; /bin/busybox poweroff -f' EXIT
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
mount -t tmpfs -o noexec tmpfs /mnt
mount -t tmpfs tmpfs /tmp
cp -R /usb/. /mnt/
insmod /loop.ko
mkdir -p /mock/class/block /mock/dev/block /mock/devices/usb5/block/sda/sda1
id=$(awk '$5=="/mnt"{print $3}' /proc/self/mountinfo)
region() {
    name=$1
    index=$2
    dd if=/dev/urandom of="/$name" bs=512 count="$3" 2>/dev/null
    losetup -r "/dev/loop$index" "/$name"
    node=/mock/class/block/$name
    mkdir -p "$node/device"
    echo MMC > "$node/device/type"
    cat "/sys/class/block/loop$index/dev" > "$node/dev"
    cat "/sys/class/block/loop$index/size" > "$node/size"
    mknod "/dev/$name" b 7 "$index"
}
region mmcblk2 0 8193
region mmcblk2boot0 1 100
region mmcblk2boot1 2 200
region mmcblk2p1 3 12
region mmcblk2rpmb 4 2
region mmcblk1 5 512
echo SD >/mock/class/block/mmcblk1/device/type
mount -o bind /mock /sys
if sh /mnt/backup; then exit 1; fi
ln -s /sys/devices/usb5/block/sda/sda1 "/sys/dev/block/$id"
sh /mnt/backup
set -- /mnt/FlashBackup/run.*
test "$#" = 1
run=$1
test -f "$run/VERIFIED"
test "$(wc -l < "$run/Sizes.tsv")" -eq 3
for n in mmcblk2 mmcblk2boot0 mmcblk2boot1; do
    cat "$run/$n.img."* | cmp - "/$n"
done
(cd "$run" && sha256sum -c SHA256SUMS)
if [ -f /mnt/FlashBackup.app ]; then
    insmod /squashfs.ko
    mkdir -p /run /app
    /bin/pandory-app /mnt/FlashBackup.app info
    echo "App inventory PASS"
fi
echo bad >> "$run/mmcblk2.img.000000"
if (cd "$run" && sha256sum -c SHA256SUMS); then exit 1; fi
mv /sys/class/block/mmcblk2boot0 /gone
rc=0
sh /mnt/backup || rc=$?
test "$rc" = 3
test -f /mnt/FlashBackup/run.*/LIMITED
mv /sys/class/block/mmcblk2 /other
if sh /mnt/backup; then exit 1; fi
mv /sys/class/block/mmcblk2boot1 /sys/class/block/nanda
mv /dev/mmcblk2boot1 /dev/nanda
rc=0
sh /mnt/backup || rc=$?
test "$rc" = 3
cmp /mmcblk2boot1 /mnt/FlashBackup/run.*/nanda.img.000000
mkdir -p /sys/firmware/devicetree/base/nand/partition1
echo nandb >/sys/firmware/devicetree/base/nand/partition1/label
sh /mnt/backup survey
grep -q "partition1/label=6e616e64620a" /mnt/FlashBackup/run.*/Inventory.txt
rc=0
sh /mnt/backup boot || rc=$?
test "$rc" = 3
grep -q 'Audited NAND driver identity: unconfirmed' /mnt/FlashBackup/run.*/Inventory.txt
test -z "$(find /mnt -name 'Boot*.bin')"
mkdir /tmp/fixtures
cd /tmp/fixtures
test-boot
sha256sum -c Boot.sha256
sha256sum -c Nand.sha256
sha256sum -c Layout.sha256
grep -q 'Boot argument partitions=boot@nanda:rootfs@nandb' Inventory.txt
if grep -q unrelated Inventory.txt; then exit 1; fi
grep -q 'Boot0 header64=' Inventory.txt
grep -q 'exceeds 32 KiB' Inventory.txt
grep -q 'Boot0 candidate offset=504 sectors=4 pages=64 blocks=4096' Inventory.txt
echo "FlashBackup PASS"
