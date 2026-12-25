# THEA1200 NAND investigation

The original 443 MiB logical backup from run.eOilFm contains a boot image
and an ext2 root. Both contain a nand.ko. Their ELF files differ but their
executable .text bytes have the same SHA-256
25f3ec439601d85f9b6c1f3b1448f013c6bdf8b75364938dd83ce4213e81f96f.
Both report GNU build ID 32f867308edd10888db3c36a492a62f0a15a7c49 and
source version CBA5087C53286D2DF29E335. No binary firmware or NAND table
is included in the project.

## SM13

The stock module has a nand_tbl symbol with 190 slots, including sentinel
entries. analyse.py only interprets the expected original module after
validating both the boot image and extracted module. The first eight bytes
of an entry are the ID pattern. The following little-endian words describe
dies, sectors per page, pages per block and blocks per die. Multiple entries
can match. A table of supported devices alone cannot identify a fitted part.
Report capacity from observed driver geometry separately from candidates.
The two logical region lengths are insufficient to derive physical offsets.

## SM14

The native ARM64 nand_ioctl dispatch in this exact module copies a 16-byte
request. Its first field is the destination pointer, followed by a 32-bit
byte count and padding. Calls at .text+0xec8 and .text+0xf24 reference
NAND_ReadBoot0 and NAND_ReadBoot1. These wrappers call nand_read_nboot_data
and nand_read_uboot_data respectively and copy data to the caller. The
latter can use single-block or multi-block reads. Separate programming and
test operations exist in the same driver. No user-selectable request number,
compatibility ioctl, writable NAND descriptor or raw device fallback is used.
The driver controls redundant copy selection and the underlying operations.
User space cannot guarantee absence of autonomous firmware or OS activity.

The driver also has internal MBR helpers. No standalone, validated
read-only MBR export was identified in the inspected dispatcher. Capturing
reported offsets and partition properties is evidence, not a raw MBR dump.
Do not attempt a write on the basis of this tool's output.

## Testing

In the build environment run python3 -B test-verify.py and python3 -B
test-analyse.py. The VM test builds test-boot.c as a separate program with
an injected synthetic reader. It validates acceptance, error and mismatch
paths. The real app on the VM must refuse the unknown kernel and save the
survey. Set PANDORY_FS to also run the stock package loader. This does not
exercise the real NAND hardware or establish that recovery works.

## SM14a and SM14b

Run bGPdEo accepted the stock Boot1 container but rejected the Boot0
signature or length. FlashBackup 3 keeps a bounded two-read header
diagnostic even when the header parser rejects the payload. The stage 0
request cannot exceed 32 KiB. The driver get_nand_para selects a parameter
base at 0x1f8 or, for an alternate layout, 0x2d4 or 0x2f4. nand_get_param
and nand_build_storage_info indicate the three geometry fields at relative
offsets 0x24, 0x28, 0x2c and eight ID bytes at 0x3c. Interpret these only
as candidates, checking for agreement with nand_tbl and observed sizes.

The original driver add_len_to_uboot_tail rounds the package to a page
boundary. All 189 nonempty nand_tbl entries have 2, 4, 8 or 16 KiB pages.
The 1,261,568-byte stock payload already ends on each boundary. The function
physic_info_add_to_uboot_tail appends 0x8000 bytes. The stock-only read
therefore requests exactly 1,294,336 bytes, twice, from the start of the
Boot1 interface. There is no arbitrary length or offset command.

clean_physic_info and check_sum_physic_info identify a little-endian
0xaa55a5a5 magic, 0x8000 size and additive checksum at offset 8 using
0xae15bc34 as the replacement word. print_boot_info labels the three words
starting at 0x10. nand_info_init_v3 references a 0xd88-byte map at 0x200.
print_mbr_data shows up to 96 entries, each 36 bytes after an eight-byte
header. This is a possible driver copy of the map. It cannot establish
actual chip placement, bad-block routing or which redundant copies are live.

Pass FLASHBACKUP_BOOT1 as the absolute path to the original Boot1.bin
when running test.sh to exercise the positive hash gate with a synthetic
tail in the isolated VM. No user firmware is included in the USB app or Git.
The test VM does not execute the vendor driver. Real record availability
and the cause of the Boot0 rejection require a fresh console run.

## SM14c–e, evidence from run.mNdaIC and the stock NAND module

The eGON.BT0 header declares 49,152 bytes. The previous 32 KiB ceiling
prevented acquisition. The larger read is restricted to this header hash.
For VM and Python tests set FLASHBACKUP_HEADER to an absolute path to the
64 diagnostic bytes. The remaining test payload is synthetic.

The map at 0x200 and the 24-byte records at 0x1200 agree. Capacity at
0x1440 is 940032 sectors. In normal boot add_nand skips entry zero and
dev_initialize limits storage to available capacity. The reserved mbr
entry occupies sectors [0,32768), boot [32768,65536), and rootfs requests
880640 sectors but only 874496 fit. This matches nanda and nandb.
UDISK starts beyond capacity at 946176. Its second length 0xffffe800
is consistent with unsigned subtraction, not a writable extent.
Neither logical node exposes the reserved bytes. Preserve both directories
and acquire that region independently before attempting reconstruction.

is_factory_bad_block scans up to 512 block/chip halfword pairs at the
saved table's 0x1e00 offset, stopping at chip 0xffff. The saved entries
are chip 0 blocks 768 and 1792. is_new_bad_block uses a separate list.
Later retirements and live translation remain unknown. The 0x144c
extent spans driver blocks 30..2047. m0_use_chip_function has a paired
path (2n, 2n+1) and change_uboot_start_block has a halving path. The
flag at 0x1c08 and 4096 physical blocks support this model. No physical
address is verified by these fields alone.

For the observed 64 pages per block, m8_read_boot0_one_1k_mode implies
a two-block stride for 128 chunks, up to four slots in blocks 0..7.
nand_read_uboot_one_in_many_block skips bad blocks. At 128 KiB per block
the package with its tail needs ten blocks, up to five slots in 8..57.
The log mentions 8..17. Blocks 58 and 59 remain unexplained. Repeated
driver reads may return the same copy. Confirm copies, ECC, spare data,
runtime mapping and an independent recovery boot on spare hardware before
treating this as a physical restore plan.
