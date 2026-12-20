#!/usr/bin/env python3
"""Summarise one or more CM4_PERF UART captures or on-card logs."""
import argparse
import re
from pathlib import Path

FIELDS = "ms epochs last lru hash rom verify rejected translate frames verify_us translate_us display_us mips".split()


def report(path, skip):
    samples = []
    with path.open(errors="replace") as log:
        for line in log:
            if "CM4 ms=" not in line:
                continue
            row = dict(re.findall(r"(\w+)=(\d+)", line.split("CM4 ", 1)[1]))
            if all(k in row for k in FIELDS) and int(row["ms"]):
                samples.append({k: int(row[k]) for k in FIELDS})
    samples = samples[skip:]
    if not samples:
        raise ValueError(f"{path} has no complete samples after skipping {skip}")
    totals = {k: sum(r[k] for r in samples) for k in FIELDS}
    sec = totals["ms"] / 1000
    mips = sum(r["mips"]*r["ms"] for r in samples) / totals["ms"]
    fast = sum(totals[k] for k in ("last", "lru", "hash", "rom"))
    frames = totals["frames"]
    display = f'{totals["display_us"]/frames:.1f}' if frames else "n/a"
    print(f"{path}  {sec:.2f}s  {mips:.2f} MIPS  {frames/sec:.2f} calls/s  {display} us/call")
    print(f'  per second  fast={fast/sec:.1f} rom={totals["rom"]/sec:.1f} '
          f'verify={totals["verify"]/sec:.1f} rejected={totals["rejected"]/sec:.1f} '
          f'translate={totals["translate"]/sec:.1f}')
    print(f'  ms per second  verify={totals["verify_us"]/1000/sec:.2f} '
          f'translate={totals["translate_us"]/1000/sec:.2f} '
          f'display={totals["display_us"]/1000/sec:.2f}')


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--skip", type=int, default=0, help="discard initial complete samples per log")
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    if args.skip < 0:
        parser.error("--skip must be non-negative")
    try:
        for path in args.logs:
            report(path, args.skip)
    except (OSError, ValueError) as error:
        parser.error(str(error))
