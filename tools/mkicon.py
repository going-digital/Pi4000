#!/usr/bin/env python3
"""mkicon.py - writes a classic AmigaOS icon (.info, OS 2.x format):
a small two-plane picture, a type, an optional default tool and tool types.
Pi4000 uses it for the helpers on the drive Pi4000 (amiga/hdd/Pi4000).
usage: mkicon.py out.info tool|project|disk [--tool DEFAULTTOOL] [--stack N] [TOOLTYPE ...]
SPDX-License-Identifier: MIT"""
import struct, sys

W, H = 32, 16
# 0 = background, 1 = black, 2 = white, 3 = blue (Workbench 2.x+ palette)
PIC = [
    "................................",
    "..1111111111111111111111111111..",
    "..1222222222222222222222222221..",
    "..1233333333333333333333333321..",
    "..1232222222222222222222222321..",
    "..1232111121111211112111122321..",
    "..1232222222222222222222222321..",
    "..1232111111211111121111122321..",
    "..1232222222222222222222222321..",
    "..1232111211111211111111222321..",
    "..1232222222222222222222222321..",
    "..1233333333333333333333333321..",
    "..1222222222222222222222222221..",
    "..1111111111111111111111111111..",
    "................................",
    "................................",
]

def planes():
    out = b""
    for bit in (1, 2):
        for row in PIC:
            v = 0
            for x, ch in enumerate(row):
                n = 0 if ch == "." else int(ch)
                if n & bit: v |= 1 << (W - 1 - x)
            out += struct.pack(">I", v)
    return out

def bstr(s):
    b = s.encode("latin-1") + b"\0"
    return struct.pack(">I", len(b)) + b

def main():
    a = sys.argv[1:]
    out, kind = a[0], a[1]
    tool, stack, tts = None, 4096, []
    i = 2
    while i < len(a):
        if a[i] == "--tool": tool = a[i + 1]; i += 2
        elif a[i] == "--stack": stack = int(a[i + 1]); i += 2
        else: tts.append(a[i]); i += 1
    typ = {"disk": 1, "tool": 3, "project": 4}[kind]
    gadget = struct.pack(">IhhHHHHHIIIIIHI", 0, 0, 0, W, H + 1, 5, 3, 1, 1, 0, 0, 0, 0, 0, 1)
    d = struct.pack(">HH", 0xE310, 1) + gadget
    d += struct.pack(">BBIIiiIII", typ, 0, 1 if tool else 0, 1 if tts else 0,
                     -0x80000000, -0x80000000, 0, 0, stack)
    assert len(d) == 78
    d += struct.pack(">hhhhhIBBI", 0, 0, W, H, 2, 1, 3, 0, 0)
    d += planes()
    if tool: d += bstr(tool)
    if tts:
        d += struct.pack(">I", (len(tts) + 1) * 4)
        for t in tts: d += bstr(t)
    open(out, "wb").write(d)

main()
