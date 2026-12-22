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

## Original WP76 Mac results at PAL field 520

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

### Original ECS discrepancies (resolved below)

| Disk | Original photo decode | Original Mac capture |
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

## Follow-up · IPL photographs and CIA alarms

The complete Mac rerun at field 520 produced **312 decoded matches,
zero decoded mismatches, 200 measurements and 1,367 review cases**.
All 1,879 profiles completed. Twelve guest hashes changed from WP76.
The five targeted cases passed a separate strict run.

The two IPL differences were photo sampling errors. On the tilted CRT
photographs, the final yellow pulse falls below the left blue lines in
block five of ADDA1l and block six of PEA6. The decoder now searches the
whole block and six rows below it at 800 × 600. Extending the top as well
picked up the previous block in DBEQ1. Both guest frames are byte-identical
to the previous baseline. All 180 earlier matches remain, with 182 matches
and 12 ambiguous cases across the 194 IPL profiles.

The two todvice programs count alarms over 25 PAL fields. Both expect
two events per pass. Writing a counter or alarm byte that changes the
comparator from unequal to equal now schedules an event for the next
CIA E clock. The counter can also match transiently at the low 12-bit
carry before the upper bits advance. This second comparison applies only
to increments. See the [WinUAE CIA implementation](https://github.com/tonioni/WinUAE/blob/master/cia.cpp)
for the carry model.

In tod3, the level-six handler clears CRB, which selects the counter for
subsequent writes. Immediate delivery interrupted the sequence before the
write selecting the alarm. Delaying delivery to the next E clock restores
the photographed BBYYYYBBYYYY pattern. The timing sweep also matched at
longer delays through 30 colour clocks, so the photograph alone cannot
establish exact interrupt latency.

Seven TOD frame hashes changed. Alongside tod3 and the two green alarm
screens, visual inspection of todbug1, todbug3, todbug4 and todint2
showed changes in the cyan bands, blue field or interrupt stripes.
Those four remain visual checks.

The wider run also shifted a narrow strip in Copper skipbfd3 and two
POT tests. Two extra cold boots of each disk reproduced the new frames.
The skipbfd3 pattern still matches BYBYBB. **Open issue** — cmp0lo and
cmp1lo already showed red instead of the photographed green in WP76.
The changed pixels are confined to a 72 × 4 region in each. The hashes
record current output for regression testing. Both remain under review.

The Paula dmatim3 and basicint6 timing charts also changed reproducibly
in two additional runs each. The first now has grey lines in the upper
sync region. Bar positions in both charts still differ from the photographs.
These remain unresolved timing measurements outside the five probes.

### Focused regression

Use a fresh output directory and the same variables as above. Repeat
--profile for exact model and disk paths. Unknown or excluded names fail
the selection. All five must match their hardware feature and frame hash.

```sh
python3 -B benchmarks/corpus000.py "$cache" "$(mktemp -d)" \
  --host "$host" --rom "$KS13" --fetch --jobs 4 --strict \
  --baseline benchmarks/corpus000-frames.json \
  --profile ecs/CPU/IPL/ADD/ADDA1l --profile ecs/CPU/IPL/PEA/PEA6 \
  --profile ecs/CIA/TOD/tod/tod3 --profile ecs/CIA/TOD/todvice/0alarm \
  --profile ecs/CIA/TOD/todvice/1alarm
```
