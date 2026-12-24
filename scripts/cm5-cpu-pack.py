#!/usr/bin/env python3
"""Stage three trusted menu kernels into a NEW directory. Never write a live boot volume."""
import argparse
import pathlib
import struct

TAGS = ("040", "060", "hyb")
STANZA = b"[cm5]\ninclude cpu.txt\n[all]\n"


def prepare(tag, path):
    data = path.read_bytes()
    if not 65536 <= len(data) <= (64 << 20) - 12:
        raise ValueError(f"{path}: unexpected kernel size")
    markers = [model for model in TAGS if b"Pi4000-CPU:" + model.encode() in data]
    if markers != [tag] or data[-12:-7] == b"P4CPU":
        raise ValueError(f"{path}: expected fresh {tag} kernel, found {markers}")
    # Framing and model identification only. Inputs must be trusted local builds.
    return data + b"P4CPU" + tag.encode() + struct.pack("<I", len(data) + 12)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for tag in TAGS:
        parser.add_argument("cpu" + tag, type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    args = parser.parse_args()
    images = {tag: prepare(tag, getattr(args, "cpu" + tag)) for tag in TAGS}
    args.output.mkdir()
    for tag, data in images.items():
        (args.output / f"cpu{tag}.img").write_bytes(data)
    (args.output / "cpu.txt").write_bytes(b"kernel=cpu040.img\n")
    # Deliberately separate from config.txt. Keep the user's normal boot as fallback.
    (args.output / "append-to-config.txt").write_bytes(b"\n" + STANZA)


if __name__ == "__main__":
    main()
