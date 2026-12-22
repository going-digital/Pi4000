#!/usr/bin/env python3
"""Verify the bundled CYW43455 files or the contents of a staged amiga/wlan."""
import argparse
from hashlib import sha256
from pathlib import Path

# RPi-Distro/firmware-nonfree c9d3ae6584ab79d19a4f94ccf701e888f9f87a53,
# debian/config/brcm80211. Pi4000 ships the minimal binary.
EXPECTED = {
    "43455.bin": "3075cb0bdc4b28ed4f08e01b1a216d0ebc70f4022d9d3272a4a43b3c90456e60",
    "43455.clm_blob": "9823842cae9fb9a5dd1e5fb31f595516ec7deee341354bef30bb3026eee29cc1",
    "43455.txt": "ca709be81a78bdb6932936374f39943acbd7af07fae6151011127599a3ce9e3d",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", nargs="?", type=Path,
                        default=Path(__file__).resolve().parents[1] / "image/wlan")
    directory = parser.parse_args().directory
    failed = []
    for name, expected in EXPECTED.items():
        path = directory / name
        if not path.is_file() or path.stat().st_size > 1024 * 1024 or sha256(path.read_bytes()).hexdigest() != expected:
            failed.append(name)
    if failed:
        parser.error("Missing or different from Pi4000's pinned files: " + ", ".join(failed))
    print("CYW43455 firmware, NVRAM and regulatory data match the pinned files")


if __name__ == "__main__":
    main()
