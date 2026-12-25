# FlashBackup for THEA1200

Run from the Pandory Linux terminal with network adapters disconnected.
Use a trusted USB stick. Leave the console idle, close games, finish saves and
keep power and USB connected until the command returns.

    sh /mnt/backup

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
