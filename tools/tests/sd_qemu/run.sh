#!/usr/bin/env bash
# The Pi 4 SD driver in QEMU (raspi3b's SDHCI stands in for EMMC2): little and
# big endian, an SDSC and an SDHC card. Needs aarch64-linux-gnu-gcc and
# qemu-system-aarch64. Prints "DONE fails 0" four times when all is well.
set -eu
cd "$(dirname "$0")"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
A=../../../machine/arm
for E in "" "-mbig-endian"; do
  aarch64-linux-gnu-gcc $E -O2 -mno-outline-atomics -ffreestanding -nostdlib -mgeneral-regs-only -fno-builtin \
      -Iinc -I$A -c start.S t.c sdw.c
  mv start.o t.o sdw.o "$T/"
  aarch64-linux-gnu-ld $([ -n "$E" ] && echo -EB) -T link.ld -o "$T/t.elf" "$T/start.o" "$T/t.o" "$T/sdw.o" 2>/dev/null
  for SZ in 128M 8G; do
    rm -f "$T/sd.img"; truncate -s $SZ "$T/sd.img"
    timeout 40 qemu-system-aarch64 -M raspi3b -kernel "$T/t.elf" -drive file="$T/sd.img",if=sd,format=raw \
        -serial file:"$T/out.txt" -display none 2>/dev/null || true
    echo "== ${E:-little endian} $SZ: $(grep -a DONE "$T/out.txt" || echo 'NO RESULT')"
  done
done
