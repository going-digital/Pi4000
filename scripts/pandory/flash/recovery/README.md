# THEA1200 recovery preparation, SM15–SM17

No restore clearance. Only the explicit fel command contacts USB. Run these
commands from this directory. Keep the private captures and generated reports
outside Git. The audit pins the five reference images for this particular unit.
A different capture needs its own review.

## Mac checks

Use Python 3.11+, fdtget from dtc, and LLVM objdump (or Xcode command line
tools). BOOT is the directory containing the FlashBackup 4 files. LOGICAL
contains the original nanda and nandb files. Paths should be absolute.

    python3 -B inspect_backup.py audit "$BOOT" "$LOGICAL"
    python3 -B -m unittest -v test_recovery
    FLASH_RUN="$BOOT" python3 -B -m unittest -v test_recovery

The second test invocation uses real payloads inside **synthetic** page
records. Neither test reads a chip. Test output includes fake FEL replies,
invented spare bytes and an artificial bad block at index 9. No trace is
retained. To repeat the older verifier tests run test-analyse.py and
test-verify.py with Python from the parent directory.

## SM15 – independent entry

For a later hardware session, establish the board's OTG wiring, power source
and FEL entry method first. Avoid connecting two supplies together. With
only the intended board in FEL mode and sunxi-tools installed, run

    python3 -B inspect_backup.py fel

This sends only the [sunxi-fel version query](https://github.com/linux-sunxi/sunxi-tools/blob/master/fel.c).
It expects a single H6 reply (1728). This identifies a SoC family only.
Stop there. No SPL, DRAM setup, memory transfer, reset or storage command
is provided. No device, a timeout or an unfamiliar response is an error.

For an isolated Apple silicon VM with Zig 0.14.1, cpio, vfkit and a trusted
ARM64 VM Linux Image, set IMAGE to its path. Optionally set VFKIT.

    bash ram.sh /tmp/new-vm-dir vm
    bash ram.sh /tmp/new-hold-dir

Each output directory must be new. The VM attaches only a serial console
and uses 512 MiB. The VM build powers off after the inventory. The hold
build waits indefinitely. Both archives contain just a static init plus
empty dev and sys directories. Init mounts sysfs read-only and checks for
unexpected NAND or MTD devices. This is a diagnostic after kernel startup.
It cannot prevent a kernel with built-in storage support from touching NAND.

Boot1's DT names arm,sun50iw6p1, UART0 at 0x05000000 and the NAND controller
at 0x04011000. The static chosen node uses ttyS0. Verify the actual UART
routing and voltage separately. Of the 27 candidate words from Boot0 +56,
11 differ from the static DT, including para1, para2 and timing fields.
Neither set alone establishes live memory size or configuration.

Before a board RAM boot, confirm DRAM topology and the early boot settings,
validate a RAM-only first stage with no flash fallback, test a bounded RAM
region, and review the ARM64 handoff and memory reservations. Use a dedicated
kernel without NAND support, an appropriate DT with storage disabled and
a verified console. The VM kernel and stock Boot0, U-Boot, DT and initrd
are unsuitable as a ready-made FEL bundle. Booting stock init can start
the flash driver and mount the root filesystem.

## SM16 – reserved logical area

The ARM reader in the captured U-Boot component at +0x67b0 uses index << 5
and 32 sectors per call via +0x36020. It checks softw411 at byte 8, CRC
over the next 0x3ffc bytes starting at byte 4, and tries up to four slots
(+0x68b8). These are logical sector positions 0, 32, 64 and 96 relative
to that reader. Its backend uses an indirect call. No raw address follows.
The string inside U-Boot is a comparison constant. No matching valid record
was found in the five reference files.

An independent logical reader should acquire the first 64 KiB twice and
then the full 16 MiB twice. Compare whole captures byte for byte. Check
each saved prefix or region using

    python3 -B inspect_backup.py reserved "$FILE"

The conservative checker follows the [legacy Allwinner layout](https://github.com/allwinner-zh/bootloader/blob/master/u-boot-2011.09/include/sunxi_mbr.h).
It requires four ordered, matching CRC-valid candidates with the saved
partition names and requested lengths, with or without the mbr entry.
The copy/index conventions and partition fields need live confirmation.
A rejection calls for investigation. Even success says nothing about the
remaining 15.9375 MiB. Keep every byte. Do not synthesize missing fields,
fill gaps or translate offsets from the two vendor directories.

## SM17 – NAND evidence

The audit disassembles the pinned nand.ko offline and verifies call
relocations. Both first_scan_all_blocks and second_scan_all_blocks have
paths to erase_block. Background work includes read reclaim and wear
leveling. These conditional paths show why even opening only read-only
descriptors would be insufficient to guarantee no writes after driver
initialization. There is no evidence here that any particular erase ran.

The m0 read routines include ECC, randomization and spare handling.
A hardware reader still needs a reviewed controller command allowlist,
confirmation of write protection, live chip ID and geometry, mode-specific
ECC strength and randomizer settings, bad-block conventions and separate
preservation of original spare bytes. Do not load the vendor FTL. Confirm
runtime block retirement and logical translation separately. Do not apply
the source chip's factory bad-block list to replacement NAND.

    python3 -B pages.py first.trace second.trace

This is an offline comparison contract for a future reader. It accepts
two separate regular files in the following little-endian test format.

* Header <8s8sHHHH> contains TA12P001, eight ID bytes, 58 blocks,
  64 pages per block, 2048 bytes per page and spare length (1–512).
* Each page in block-major order starts with <HHBBH> for physical block,
  page, normalized bad-block indicator, ECC status and corrected bit count.
  Status 0 requires zero corrections and 1 requires a positive count.
  Unknown or uncorrectable status stops comparison, even on marked blocks.
* Follow with 2048 controller-decoded bytes and the captured spare bytes.
  Preserve any separate raw dump. The checker does not decode ECC or
  infer the marker location. Both decoded data and spare bytes must agree.

The candidate model takes 48 first KiB chunks from block 0, then whole
pages from block 8 onward, skipping consistently flagged blocks for Boot1
and its tail. It compares all three hashes. It cannot validate the reader,
authenticate independent acquisition, verify redundant copies or prove
recovery. A complete restore still needs a spare-board cold boot test.

See [SM15a, SM17a and SM19a](STAGES.md) for the isolated Boot0 replay,
freestanding stage interfaces and private Mac kit builder.
