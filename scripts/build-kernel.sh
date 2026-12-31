#!/usr/bin/env bash
# Pi4000: Emu68 Kernel bauen.
#
# Baut das Emu68-AGA-STORM Kernel-Image (Emu68.img) aus dem Quellcode
# in machine/ und legt die Ausgabe in work/build/Emu68.img ab.
#
# Voraussetzungen:
#   - aarch64-linux-gnu-gcc (AArch64 Cross-Compiler)
#   - cmake >= 3.13
#   - make
#
# Verwendung:
#   scripts/build-kernel.sh [DEBUG]
#   DEBUG=1 scripts/build-kernel.sh

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$REPO_ROOT/work/build"
SRC_DIR="$REPO_ROOT/machine"
if [[ ${PI4000_LAB:-OFF} == ON && ${PI:-} != 5 ]]; then
    echo "PI4000_LAB requires PI=5 on this branch" >&2
    exit 2
fi

# Separate little-endian qualification image. Never replace the Emu68 kernel.
if [[ ${STOCK_CM5:-OFF} == ON ]]; then
    [[ ${PI:-} == 5 ]] || { echo "STOCK_CM5 requires PI=5" >&2; exit 2; }
    : "${MOIRA_DIR:?set MOIRA_DIR to the pinned checkout from scripts/m68000/test.sh}"
    git -C "$MOIRA_DIR" diff --quiet HEAD -- Moira || { echo "Modified Moira sources" >&2; exit 2; }
    target="$BUILD_DIR/cm5-stock"
    cmake -S "$SCRIPT_DIR/m68000" -B "$target" -DSTOCK_CM5=ON -DSTOCK_CDC="${STOCK_CDC:-OFF}" \
        -DCMAKE_TOOLCHAIN_FILE="$SCRIPT_DIR/m68000/cm5/toolchain.cmake" \
        -DMOIRA_DIR="$(cd "$MOIRA_DIR" && pwd)" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$target" --parallel 4
    aarch64-none-elf-size "$target/a500"
    echo "Stock qualification kernel in $target/kernel-stock.img"
    exit 0
fi
# 3 = Pi 3/3+/Zero 2 W, 4 = Pi 4/400/CM4; ohne PI: beide (sonst veraltet einer im Image)
if [[ -z "${PI:-}" ]]; then
    PI=3 "$0" "$@" && PI=4 "$0" "$@"
    exit $?
fi
OUT_IMG="$BUILD_DIR/Emu68-pi$PI.img"

DEBUG="${1:-${DEBUG:-0}}"
BUILD_TYPE="Release"
[[ "$DEBUG" == "1" || "$DEBUG" == "DEBUG" ]] && BUILD_TYPE="Debug"

mkdir -p "$BUILD_DIR"

echo "Pi4000: Baue Emu68 AGA-STORM ($BUILD_TYPE)..."
echo "  Quelle : $SRC_DIR"
echo "  Ausgabe: $BUILD_DIR"
echo ""

# Prüfe Cross-Compiler
if ! command -v aarch64-linux-gnu-gcc &>/dev/null; then
    echo "FEHLER: aarch64-linux-gnu-gcc nicht gefunden." >&2
    echo "  Ubuntu/Debian: sudo apt install gcc-aarch64-linux-gnu" >&2
    exit 1
fi

if ! command -v cmake &>/dev/null; then
    echo "FEHLER: cmake nicht gefunden." >&2
    echo "  Ubuntu/Debian: sudo apt install cmake" >&2
    exit 1
fi

CMAKE_BUILD="$BUILD_DIR/cmake-build-pi$PI"
BCM2712=OFF
if [[ "$PI" == "5" ]]; then
    # CM5 / Pi 5 (BCM2712): eigener Kernel, nicht im Standard-Durchlauf.
    # USB über den DWC2 des BCM2712 (die CM4-kompatiblen USB-2-Pins) mit TinyUSB.
    AGA_PI3=OFF; DIST=OFF; BCM2712=ON
    USB_OPTS="-DFRF_USB_HOST=ON -DFRF_USB_NATIVE_DWC2=ON -DFRF_USB_TINYUSB=ON -DFRF_TINYUSB_MSC_WRITE=ON"
elif [[ "$PI" == "3" ]]; then
    AGA_PI3=ON; DIST=ON
    # TinyUSB über den DWC2-Controller des Pi 3 (Tastatur, Maus, Pads, Sticks)
    USB_OPTS="-DFRF_USB_HOST=ON -DFRF_USB_NATIVE_DWC2=ON -DFRF_USB_TINYUSB=ON -DFRF_TINYUSB_MSC_WRITE=ON"
else
    AGA_PI3=OFF; DIST=OFF
    # Pi 4 / 400: USB über den VL805 (xHCI über PCIe), CM4: über den
    # eingebauten xHCI des BCM2711 - beides machine/arm/bm_xhci.c, nicht TinyUSB.
    USB_OPTS="-DFRF_USB_HOST=OFF -DFRF_USB_NATIVE_DWC2=OFF -DFRF_USB_TINYUSB=OFF -DFRF_TINYUSB_MSC_WRITE=OFF"
fi
echo "  Ziel   : Raspberry Pi $PI (AGA_PI3=$AGA_PI3)"
mkdir -p "$CMAKE_BUILD"

# CMake konfigurieren — Optionen wie docs/BUILD_1.123-1P.md.
# AGA_PI3=ON: Pi-3-Kernel (VideoCore IV). AGA_PI3=OFF: Pi-4-Kernel.
# Beide nacheinander: PI=3 scripts/build-kernel.sh && PI=4 scripts/build-kernel.sh
# AGA_PISTORM    = virtueller AGA-Chipsatz (Emu68-AGA-STORM)
# FRF_VIRTUAL_AGA= Disk-/OSD-Integration + FAT32-Daten-Partition-Scanner
relaxed_fp64="${CM5_RELAXED_FP64:-${CM5_060_HYBRID:-OFF}}"
cmake -S "$SRC_DIR/Emu68" -B "$CMAKE_BUILD" \
    -DCMAKE_TOOLCHAIN_FILE="$SRC_DIR/Emu68/toolchains/aarch64-linux-gnu-13.cmake" \
    -DEMU68_CHAIN="${EMU68_CHAIN:-OFF}" \
    -DCM5_FP_LINK="${CM5_FP_LINK:-$relaxed_fp64}" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DVARIANT=pistorm-classic \
    -DCM5_WIFI="${CM5_WIFI:-OFF}" \
    -DCM5_WIFI_COUNTRY="${CM5_WIFI_COUNTRY:-}" \
    -DCM5_SMB="${CM5_SMB:-OFF}" \
    -DCM5_NVME_WRITES="${CM5_NVME_WRITES:-OFF}" \
    -DCM5_NVME_CHECK="${CM5_NVME_CHECK:-OFF}" \
    -DCM5_NVME="${CM5_NVME:-OFF}" \
    -DCM5_IO_FAN="${CM5_IO_FAN:-OFF}" \
    -DCM5_USB_SERIAL="${CM5_USB_SERIAL:-OFF}" \
    -DCM5_STORAGE_RO="${CM5_STORAGE_RO:-OFF}" \
    -DCM5_IO_TEST="${CM5_IO_TEST:-OFF}" \
    -DCM5_060_HYBRID="${CM5_060_HYBRID:-OFF}" \
    -DCM5_68060="${CM5_68060:-OFF}" \
    -DCM5_JIT_REGISTER_FCMP="${CM5_JIT_REGISTER_FCMP:-ON}" \
    -DCM5_FP_PAIR="${CM5_FP_PAIR:-ON}" \
    -DCM5_FP_LOOP_JOIN="${CM5_FP_LOOP_JOIN:-$relaxed_fp64}" \
    -DCM5_FP_MIXED_SOURCE="${CM5_FP_MIXED_SOURCE:-$relaxed_fp64}" \
    -DCM5_FP64_OFFSETS="${CM5_FP64_OFFSETS:-$relaxed_fp64}" \
    -DCM5_RELAXED_FP64="$relaxed_fp64" \
    -DCM5_STRICT_FP="${CM5_STRICT_FP:-ON}" \
    -DCM5_FAST_FP="${CM5_FAST_FP:-OFF}" \
    -DCM5_PERF="${CM5_PERF:-OFF}" \
    -DCM5_REVALIDATE="${CM5_REVALIDATE:-OFF}" \
    -DCM5_CODEGEN="${CM5_CODEGEN:-OFF}" \
    -DCM5_VIDEO="${CM5_VIDEO:-OFF}" \
    -DTHEA1200PLUS_LEDS="${THEA1200PLUS_LEDS:-OFF}" \
    -DAGA_PI3=$AGA_PI3 \
    -DEMU68_BCM2712=$BCM2712 \
    -DAGA_PISTORM="$SRC_DIR" \
    -DCM5_HYBRID_ADF="${CM5_HYBRID_ADF:-}" \
    -DCM5_HYBRID_CORPUS="${CM5_HYBRID_CORPUS:-OFF}" \
    -DCM5_CPU_PROFILE="${CM5_CPU_PROFILE:-off}" \
    -DCM5_RETROBENCH="${CM5_RETROBENCH:-OFF}" \
    -DCM5_FP_PHASES="${CM5_FP_PHASES:-OFF}" \
    -DCM5_LIVE_PROFILE="${CM5_LIVE_PROFILE:-OFF}" \
    -DCM5_PIXEL_PROFILE="${CM5_PIXEL_PROFILE:-OFF}" \
    -DCM5_ORBIT_PROFILE="${CM5_ORBIT_PROFILE:-OFF}" \
    -DCM5_SCENES="${CM5_SCENES:-OFF}" \
    -DCM5_JOBS="${CM5_JOBS:-OFF}" \
    -DCM5_DEPLOY="${CM5_DEPLOY:-OFF}" \
    -DCM5_LAB_ROLE="${CM5_LAB_ROLE:-off}" \
    -DPI4000_LAB="${PI4000_LAB:-OFF}" \
    -DFRF_VIRTUAL_AGA=ON \
    $USB_OPTS \
    -DFRF_DISTRIBUTION_BUILD=$DIST \
    -DFRF_RTG_HANDOFF=ON \
    -DFRF_SNAP_DEV_CAPTURE=ON \
    -DAGA_DIAG=OFF \
    -DAGA_PROBES=OFF \
    -DFRF_USB_DIAG_HOLD=OFF \
    -DEMU68_SKIP_PPC_ROM=ON \
    -DEMU68_SKIP_FIRMWARE=ON \
    2>&1 | tail -5

# Standard-Modelle (image/config/*.uae) in den Kernel einbetten
python3 "$REPO_ROOT/scripts/gen-default-cfg.py"

# Bauen
cmake --build "$CMAKE_BUILD" --parallel "$(nproc)" 2>&1

# Suche nach Ausgabe-Image (unkomprimiert oder gzip)
BUILT=""
BUILT_GZ=""
for candidate in \
    "$CMAKE_BUILD/Emu68.img" \
    "$CMAKE_BUILD/Emu68/Emu68.img" \
    "$CMAKE_BUILD/out/Emu68.img"
do
    if [[ -f "$candidate" ]]; then
        BUILT="$candidate"
        break
    fi
done
for candidate_gz in \
    "$CMAKE_BUILD/Emu68.img.gz" \
    "$CMAKE_BUILD/Emu68/Emu68.img.gz" \
    "$CMAKE_BUILD/out/Emu68.img.gz"
do
    if [[ -f "$candidate_gz" ]]; then
        BUILT_GZ="$candidate_gz"
        break
    fi
done

if [[ -z "$BUILT" ]]; then
    # Allgemeinere Suche
    BUILT=$(find "$CMAKE_BUILD" -name "Emu68.img" 2>/dev/null | head -1 || true)
fi
if [[ -z "$BUILT_GZ" ]]; then
    BUILT_GZ=$(find "$CMAKE_BUILD" -name "Emu68.img.gz" 2>/dev/null | head -1 || true)
fi

if [[ -n "$BUILT" ]]; then
    cp "$BUILT" "$OUT_IMG"
elif [[ -n "$BUILT_GZ" ]]; then
    # Das Build-System liefert nur .gz — entpacken
    gunzip -c "$BUILT_GZ" > "$OUT_IMG"
else
    echo "FEHLER: Emu68.img (oder .img.gz) nach dem Build nicht gefunden." >&2
    echo "  Überprüfe die CMake-Ausgabe in $CMAKE_BUILD" >&2
    exit 1
fi

SIZE=$(stat -c %s "$OUT_IMG")
echo ""
echo "Fertig: $OUT_IMG ($(( SIZE / 1024 )) KB)"
echo "Nächster Schritt: scripts/build-initramfs.sh && scripts/make-image.sh"
