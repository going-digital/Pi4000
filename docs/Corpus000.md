# WP76 · Full PAL A500 photo corpus

The Mac runner boots the photographed OCS and ECS cases from
[vAmigaTS at 119af0a](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8).
Of 2,204 ADF directories, 1,520 have recognised A500 photos. These contain
1,516 distinct disk images across 27 categories. There are 427 OCS profiles
(512 KiB) and 1,452 ECS profiles (1 MiB), with 359 directories covered by both.
One OCS disk (Denise/Misc/ThirdParty/losso) has eight photos. All are retained
for review, giving 1,886 photos in total.

## Reproduce on macOS

Build the stock a500 host as in [Host000](Host000.md). Set host to the
executable path and KS13 to your own Kickstart 34.005 ROM. Use Python 3.10+
with Pillow and NumPy installed. From the repository root run

```sh
cache="$HOME/Library/Caches/pi4000-vamiga"
out="$(mktemp -d)"
python3 -B benchmarks/corpus000.py "$cache" "$out" --host "$host" --rom "$KS13" \
  --fetch --jobs 4 --baseline benchmarks/corpus000-frames.json
python3 -B benchmarks/corpus000_report.py "$cache" "$out"
open "$out/review.html"
```

Allow about 491 MiB for the cache plus space for temporary disks, frames and
the report. The manifest pins paths and Git blob IDs. The runner verifies the
downloaded files and stores compressed disks. Omit --fetch for offline runs
with a populated cache. Use a fresh output directory for independent boots.
With --resume the runner checks host, ROM and manifest identity and reuses
verified PNGs and recorded frame hashes from capture.jsonl. The offline HTML
pairs thumbnails and supports filtering by status, category and disk name.
Generate it once per output directory.

Repeat --category to limit the selection. For a positive hardware feature
check add --category CPU/Exceptions --strict. All 52 exception profiles use
slow RAM. Execution failures and changed or missing baseline entries return
nonzero. Strict mode also fails for anything other than a decoded match, so
the full corpus is expected to fail strict mode.

## Mac results at PAL field 520

All 1,879 profiles completed. Rechecking the saved captures against the
new PPM SHA-256 baseline found zero changes. A stable hash detects future
regressions but says nothing about hardware accuracy on its own.

| Outcome | Profiles | Evidence |
| --- | ---: | --- |
| Match | 307 | Selected features agree, including 180 IPL and 52 exception cases |
| Mismatch | 5 | Decoded differences listed below |
| Measured | 200 | 192 CPU timing widths and 8 visible IRQ endpoints without pass thresholds |
| Review | 1,367 | 1,342 visual comparisons, 24 ambiguous decodes and one multi-photo case |

Timing widths use seven blocks and white marks eight colour clocks apart.
Clipped endpoints are excluded. Cropping, exposure and monitor colour affect
image distances, so use these only to prioritise inspection. A single field
cannot verify the entire execution or establish cycle accuracy.

### Open ECS discrepancies

| Disk | Hardware photo | Mac capture |
| --- | --- | --- |
| CPU/IPL/ADD/ADDA1l | 4 yellow pulses | 5 |
| CPU/IPL/PEA/PEA6 | 5 yellow pulses | 6 |
| CIA/TOD/tod/tod3 | BBYYYYBBYYYY | All blue |
| CIA/TOD/todvice/0alarm | Green | Red |
| CIA/TOD/todvice/1alarm | Green | Red |

The decoder now distinguishes orange from yellow on the TRAPV2 photo.
Eight beam-write profiles deliberately vary field length, so their checks
bound the line total and verify refresh grants instead of requiring a fixed
PAL line count. A trial comparing the alarm immediately on a TOD low-byte
write changed three of 22 TOD results without reproducing the references.
The emulator remains unchanged pending targeted interrupt and TOD traces.
