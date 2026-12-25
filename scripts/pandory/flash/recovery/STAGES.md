# THEA1200 private recovery kit • SM15a / SM17a / SM19a

Keep this archive private. It includes the owner's original firmware and
filesystem. Store a second copy on independent media. Retain the archive
SHA-256 separately. Nothing here can restore or program NAND.

## Use on the Mac

Extract the whole ZIP. Run Verify.command from the extracted folder.
It checks the manifest, hashes all packaged data and runs the bundled Mac
simulator using the saved Boot0 parameters. No board, Python, Homebrew,
compiler, Internet connection or USB access is needed for this check.
If it fails, keep the originals and compare with the independent copy.
The manifest detects changes. Authenticate the archive separately against
the SHA-256 recorded when it was built.

See Evidence.txt for the original logical image and boot checks. The
LIMITED marker remains appropriate. The archive contains FlashBackup 4
boot data, the two earlier logical images and inventories. It does not
contain the reserved 16 MiB, physical spare data or secondary boot copies.
The ram/initramfs file is an inert inventory diagnostic for a separately
reviewed Linux kernel. Do not send this archive or its contents to FEL.

## SM15a • DRAM

In this Boot0 Thumb code, +0x39b0 loads the pointer at +0x3aa0 (0x20038)
and calls +0x706c. The 27 words start at byte 56. The type string and
value 3 indicate DDR3. The static DT agrees on clock field 924, type,
ZQ and ODT. Eleven words differ, including geometry and timings. The
DDR3 path requests 1500 from the power routine, in the firmware's mV
units. This is analysis of a call argument, not a voltage recommendation.

At +0x7092 TPR13 bit zero skips the optional scan for this table.
At +0x70e8 PARA2 bit 31 is clear, selecting the +0x6380 sizing path.
PARA1 fields sum to 10 + 14 + 3 + 0. The rank term is zero, the low
PARA2 nibble is zero and the adjustment is 18. Thus 2^9 = 512 MiB.
The DT pair adds one address bit giving 1024 MiB under that formula.
Boot0 updates PARA2 after sizing. Use the earlier table as a candidate
only. This does not measure the fitted RAM.

replay_dram.py executes a restricted set of the owner's Thumb instructions
in Unicorn. It simulates power, PHY training, logging and a post-training
helper. The sizing and two 16 KiB RAM pattern tests run in virtual memory.
No NAND or host device mapping exists. dram.c is a separate freestanding
stage with an injected trainer and reversible sparse scratch tests. Its
input must come from the pinned Boot0. Only the mock backend is provided.
Actual rail sequencing, clock setup, PHY calibration and FEL handoff remain
unimplemented. A board backend must run from SRAM with reserved uncached
scratch, verified power, independent console and bounded timeouts.

## SM17a • Controller

nfc.c uses controller-relative PIO operations. The stock nand.ko fill_nctri
and _normal_cmd_io_send routines corroborate register offsets and transfer
bits. Compare the [Linux sunxi implementation](https://github.com/torvalds/linux/blob/master/drivers/mtd/nand/raw/sunxi_nand.c).
The upstream H616 entry alone does not establish compatibility with H6.
Only READ ID (90h) and large-page READ (00h/30h) are issued. The API
requires a protected, preconfigured CS0, RB0, 8-bit controller with raw
mode and checks readiness and completion. No DMA, reset, data-out,
program, erase or arbitrary command interface exists.

The simulator models one candidate geometry. Its 64 spare bytes are a
test fixture. Confirm physical WP, clocks, bus timing, OOB size, marker
positions and identity before designing a board transport. out.valid
must be nonzero before consuming data. Two matching raw reads cannot
establish ECC correctness. Preserve unmodified raw data separately.
Do not pass raw output to pages.py until a validated decoder handles
randomization, ECC and spare layout. No physical transport is included.

## Rebuild and repeat from the repository

See README.md for audit dependencies. Use Apple clang, Zig 0.14.1 and
Python 3.11+ in this directory. The optional instruction replay needs
Unicorn 2.1.4. BOOT and LOGICAL point to the two verified input folders.

    python3 -B replay_dram.py "$BOOT/Boot0.bin"
    clang -Wall -Wextra -Werror -fsanitize=address,undefined dram.c nfc.c test_h6.c -o /tmp/test-h6
    /tmp/test-h6
    python3 -B kit.py "$BOOT" "$LOGICAL" /path/outside/git/private.zip

Hardware gates remain an H6 version reply, independent RAM boot, verified
write protection, comparison of two independent captures, full reserved
area and block-map validation, then recovery testing on matching spare
hardware. Keep the original console read-only.
