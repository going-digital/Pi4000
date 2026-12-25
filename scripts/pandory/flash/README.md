# FlashBackup 4 for THEA1200

Run from the Pandory Linux terminal with network adapters disconnected.
Use a trusted USB stick. Leave the console idle, close games, finish saves and
keep power and USB connected until the command returns.

    sh /mnt/backup

## SM14c through SM14e on the original THEA1200

For a survey and guarded Boot0 / Boot1 acquisition together run this once
after a fresh start, while early NAND messages may still be in the log.

    sh /mnt/backup boot

This creates a new run directory and leaves earlier backups alone. It does
not copy nanda and nandb again. The separate command below only surveys
the device and never issues the manufacturer's boot reads.

    sh /mnt/backup survey

Both commands save Inventory.txt with the visible devices, available block
and MTD attributes, selected NAND/partition device-tree properties (hex),
and NAND-related lines from a non-consuming read of the kernel log. Kernel
logging may be restricted or early messages may already have expired.
A Linux logical block size does not establish NAND page or erase geometry.

Only boot mode can issue vendor requests. It requires a matching 3.10.65
AArch64 kernel release, live NAND module GNU build ID and matching source
version when exposed, major/minor numbers and lengths of both logical
regions, and the original SHA-256 of nanda from run.eOilFm. Different builds
or missing build identity stop acquisition. Never force or bypass this
check. The exact 48 KiB request has only been simulated so far.

The boot mode accepts recognized eGON or TOC headers and extracts only the
declared payload. It compares two reads, checks the additive checksum and
rereads each saved USB file. Independent successes are retained. Boot.sha256
lists accepted files. Status 3 means fewer than two were obtained. Return
the stick even if there are no boot files. Always retain Inventory.txt.
Status 3 also indicates a missing NAND information record in boot mode.

### Boot0 diagnostics

Two read-only 32 KiB requests are made when the first succeeds. The report
keeps the first 64 bytes in hex only if both headers agree. It gives the
matching prefix length, zero and FF counts, possible signature offsets,
length fields, plausible NAND parameters and rejection reason. Unrecognised
headers are diagnostic evidence only. Boot0.bin requires a full matching
read pair, recognised header, bounded length and valid checksum.

Only the known 64-byte header from run.mNdaIC with a declared length of
49,152 bytes enables two exact 48 KiB reads. The original 32 KiB prefix and
both complete images must agree. No larger Boot0 request is permitted.

### NAND metadata

The survey includes only partition-related boot arguments. If Boot1 matches
the previously verified stock SHA-256, two reads of the stock package plus
its expected 32 KiB metadata record are attempted through the same Boot1
read operation. Both package copies must match the accepted Boot1. The
record must match twice and pass its own header and checksum validation.
NandInfo.bin and Nand.sha256 are separate from the unchanged Boot1.bin.
FlashBackup 4 also saves VendorMap.bin, Partition.bin and FactoryBad.bin
with Layout.sha256. The Mac analyser checks these against NandInfo.bin,
compares the two directories and reports capacity clipping and factory
bad blocks. Its estimates of redundant slots assume no bad-block skips.
These extracts contain no copy of the 16 MiB reserved region.
If the driver does not return this record, the boot files remain useful.
A vendor map in the record may be empty or stale. Its fields are not raw
flash offsets. Do not use this output for writing to a chip.

On the Mac, from FlashBackup, substitute the new folder name here.

    python3 -B analyse.py run.XXXXXX run.eOilFm/nanda.img.000000

The optional second argument lets the analyser match any logged NAND ID
against the table in your own original kernel. Candidates are estimates.
A full report needs live evidence. Missing or conflicting geometry stays
unknown. Boot1 may be a container with several boot stages. These commands
do not access secure storage, raw flash pages or device memory. No physical address is supplied to the driver. A pair of
valid boot files still leaves partition metadata, redundant copies,
bad-block handling and an independent recovery path to establish.

## Standard logical backup

For an inventory without an image use `sh /mnt/backup info`. The terminal
launcher runs directly or uses a temporary RAM copy for noexec mounts.
It falls back to the packaged Pandory app where necessary. No install on
internal storage, restore command, remount of internal filesystems or flash
write operation is included. The running OS can still write independently.

Each run gets a new FlashBackup/run.XXXXXX directory on USB. Inventory.txt
records the device and mount layout. Sources are opened read-only and checked
against sysfs. Files are raw, uncompressed and split every 1 GiB so they fit
on FAT32. The last part can be shorter. Sizes.tsv lists exact bytes per region.
SHA256SUMS records the digest of each part as read. After flushing the USB
filesystem, the program checks the saved parts and reads the flash again.

- VERIFIED means the main eMMC address space, including partition table,
  partitions and gaps, and both exposed boot areas matched. Visible eMMC
  general purpose block regions are also included. Keep areas separate.
- LIMITED means the readable regions matched but whole-device coverage
  is uncertain, for example with Allwinner nand partitions, MTD devices
  or missing boot areas. Keep the files and inspect the inventory.
- STOPPED or no completion marker means no verified backup. Read errors,
  inaccessible devices, changed contents and insufficient space are failures.
  Retry in a new directory after investigation. Do not combine runs.

This is a live logical image. It cannot guarantee an atomic point in time,
discover hidden storage, or copy RPMB, OTP, eFuses, controller configuration,
physical wear data, NAND spare bytes or bad-block metadata. MTD reads can
fail on bad blocks. Never treat a partition-only dump as a complete recovery
image. A successful comparison is not a tested restore.

Exit Pandory, shut down and reconnect the stick to your Mac. From the stick's
FlashBackup directory run the following using the actual run directory.

    python3 verify.py run.XXXXXX

This reads all files again without copying the image to the Mac. It checks
sizes, filenames, completeness and checksums. Exit status 3 means LIMITED.
To reconstruct a region on a separate disk with enough free space, concatenate
only that region's numbered parts in ascending numeric order, starting at
000000. The boot regions are independent images. Keep the original directory
and another verified copy private. Images can include saves, credentials,
licensed software and deleted data. Confirm recovery access and image coverage
before considering any write to internal flash.

## Development

Run `bash build.sh /absolute/new/staging` with Zig and SquashFS tools.
Use `python3 -B test-verify.py` for the independent verifier. Run
`bash test.sh /absolute/new/staging /absolute/new/log` with IMAGE, VFKIT,
MODLOOP and BUSYBOX from the Pandory VM test environment. Only read-only
loop fixtures in a disposable VM are used. No physical disks are attached.

## Independent recovery preparation

See [SM15–SM17](recovery/README.md) for the Mac audit, version-only FEL
probe, isolated VM test and offline partition and NAND trace checks.
These are separate from the USB application. Keep internal flash read-only.
