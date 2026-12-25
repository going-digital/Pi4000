# SPDX-License-Identifier: MPL-2.0
"""Check the measured 8-byte keyboard reports and emit evdev replay cases."""
import csv
from pathlib import Path

source = Path(__file__).resolve().parent.parent / "pandory" / "THEA1200-HID.csv"
with source.open() as f:
    rows = list(csv.DictReader(f))
for field in ("usage", "linux_code", "amiga_raw", "position"):
    assert len(rows) == len({r[field] for r in rows}) == 97, field
for r in rows:
    usage = int(r["usage"], 16)
    assert r["page"] == "0x07" and int(r["msc_scan"], 16) == 0x70000 + usage
    report = bytearray(8)
    if 0xe0 <= usage <= 0xe7:
        report[0] = 1 << (usage - 0xe0)
    else:
        report[2] = usage
    assert bytes.fromhex(r["first_report"]) == report
    assert bytes.fromhex(r["last_report"]) == bytes(8)
    expected = -1 if usage == 0x4a else int(r["amiga_raw"], 16)
    assert (expected == -1 and r["amiga_raw"] == "host") or 0 <= expected < 0x68
    print("{%d,%s,%d}," % (int(r["linux_code"]), r["linux_name"], expected))
