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
