#!/bin/bash
# SPDX-License-Identifier: MIT
set -eu
out=${1:?output directory}
mkdir -p "$out"/{obj,Devs/Networks,Devs/NetInterfaces,Prefs,C}
out=$(cd "$out" && pwd)
cd "$(dirname "$0")"
build(){
  name=$1
  shift
  objects=()
  for file in "$@"; do
    object=$out/obj/${file%.*}.o
    m68k-amiga-elf-gcc -m68020 -Os -fno-pic -ffreestanding -fno-builtin -nostdlib -fomit-frame-pointer -Wall -Wextra -Wno-volatile-register-var -Wno-array-bounds -fno-tree-loop-distribute-patterns -fno-strict-aliasing -c "$file" -o "$object"
    objects+=("$object")
  done
  m68k-amiga-elf-ld -q -T ../bmhd/bmhd.ld -o "$out/obj/net.elf" "${objects[@]}"
  python3 ../bmhd/elf2hunk.py "$out/obj/net.elf" "$out/$name"
}
build Devs/Networks/thea1200.device stubs.S device.c
cp TheA1200 "$out/Devs/NetInterfaces/"
build C/MockNet start.S check.c
build Prefs/Wireless start.S prefs.c
