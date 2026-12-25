#!/bin/busybox sh
# SPDX-License-Identifier: MPL-2.0
# Only for the isolated test VM. No disks or network attached.
[ "$$" = 1 ] || exit 2
set -eu
export PATH=/bin
trap 'echo "SM11 VM stopping"; /bin/busybox poweroff -f' EXIT
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sysfs /sys
mount -t devtmpfs devtmpfs /dev
mkdir -p /tmp /run /mnt
mount -t tmpfs tmpfs /mnt
cp -R /usb/. /mnt/
insmod /loop.ko
insmod /squashfs.ko
ln -sf /bin/pandory-app /bin/open
if [ -f /mnt/Pandory/.Apps/SyncTERM/SyncTERM.app ]; then
    cp /private.rom /mnt/Emu68/kick.rom
    cp /private.adf /mnt/Emu68/df0.adf
    for slot in SyncTERM OpenCubic; do
        /bin/open "/mnt/Pandory/.Apps/$slot/$slot.app" verify
    done
    cd /mnt/Emu68/Results
    cat plus.*/session.log
    sha256sum plus.*/diagnostics/sysinfo-*/frame.ppm
    test "$(sha256sum plus.*/diagnostics/sysinfo-1/frame.ppm | cut -d' ' -f1)" = 044e1b5c700b4ee28463681ca89ee089a5e76ecab85d438a037286a01c31fab4
    test "$(sha256sum plus.*/diagnostics/sysinfo-2/frame.ppm | cut -d' ' -f1)" = 19398e57f5ac10f664b05aec92034aec4a43c5f830ca1c4a653e481a253418e8
    test "$(sha256sum plus.*/diagnostics/sysinfo-4/frame.ppm | cut -d' ' -f1)" = 73aa04289e02a432c9ca170b111aba1ae98cdbef520f6aaf023e12d809ff49a9
    test "$(sha256sum plus.*/diagnostics/sysinfo-8/frame.ppm | cut -d' ' -f1)" = 59b97464731ff86ebb65b91dd85e10d2bb7912d2f506ce3e0c308f847cc831de

    for f in plus.*/*.json; do echo "$f"; cut -c1-440 "$f"; done
    sha256sum plus.*/*.ppm
    test "$(sha256sum plus.*/workbench.ppm | cut -d' ' -f1)" = 8960596e29bcc8bce353e7cd85cf61219211be133185a4ca401e786055c6c1d4
    test "$(sha256sum plus.*/sysinfo.ppm | cut -d' ' -f1)" = 2babf7891c54cdf5ad21d098a45219719d29db0143bc8662384d7f6a7caabaea
    if grep -q ' /tmp/pandory-app-mounts/' /proc/mounts; then exit 1; fi
    echo "SM11 PASS"
    exit 0
fi
if [ -f /mnt/diag ]; then
    /mnt/Emu68/Lab/probe selftest
    chmod 644 /mnt/Emu68/Lab/probe
    sh /mnt/diag info
    /bin/open /mnt/Pandory/.Apps/EmuLab/EmuLab.app fixtures
    if [ -f /private.rom ]; then
        cp /private.rom /mnt/Emu68/kick.rom
        cp /private.adf /mnt/Emu68/df0.adf
        sh /mnt/diag speed
        set -- /mnt/Emu68/Results/speed.*/screen.ppm
        hash=$(sha256sum "$1")
        test "${hash%% *}" = 8960596e29bcc8bce353e7cd85cf61219211be133185a4ca401e786055c6c1d4
        grep -q '"ns":[1-9]' /mnt/Emu68/Results/speed.*/profile.json
    fi
    if grep -q ' /tmp/pandory-app-mounts/' /proc/mounts; then exit 1; fi
    echo "SM11 PASS (EmuLab)"
    exit 0
fi
sh /mnt/emu
grep -q 'Emu68 app tests passed' /mnt/Emu68/check.*
if sh /mnt/emu boot; then exit 1; fi
grep -q 'Missing Kickstart' /mnt/Emu68/check.*
cp /kick.rom /mnt/THEA1200/Kickstarts/kick40068.A1200
echo bad >/mnt/Emu68/df0.adf
if sh /mnt/emu boot; then exit 1; fi
grep -q 'Expected a standard' /mnt/Emu68/check.*
rm /mnt/Emu68/df0.adf
sh /mnt/emu boot
set -- /mnt/Emu68/boot.*/screen.ppm
test "$#" = 1
test "$(wc -c < "$1")" -eq 1372815
check() {
    hash=$(sha256sum "$1")
    echo "$hash"
    test "${hash%% *}" = "$2"
}
check "$1" 381f559a23e968ef3ca8f467aaeb9abf9fcd7d48f3c3ba1f36264aa028939809
if [ -f /private.rom ]; then
    cp /private.rom /mnt/Emu68/kick.rom
    cp /private.adf /mnt/Emu68/df0.adf
    sh /mnt/emu boot
    first=$1
    set -- /mnt/Emu68/boot.*/screen.ppm
    test "$#" = 2
    for file do
        if [ "$file" != "$first" ]; then
            check "$file" 8960596e29bcc8bce353e7cd85cf61219211be133185a4ca401e786055c6c1d4
        fi
    done
fi
if grep -q ' /tmp/pandory-app-mounts/' /proc/mounts; then exit 1; fi
echo "SM11 PASS"
