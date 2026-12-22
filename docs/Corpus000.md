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
The skipbfd3 pattern still matches BYBYBB. At this point cmp0lo and
cmp1lo already showed red instead of the photographed green in WP76.
The changed pixels are confined to a 72 × 4 region in each. The hashes
record current output for regression testing. See the controller and Paula follow-up below.

The Paula dmatim3 and basicint6 timing charts also changed reproducibly
in two additional runs each. The first now has grey lines in the upper
sync region. Bar positions in both charts still differ from the photographs.
The controller and Paula follow-up below revisits both charts.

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

## Controller and Paula follow-up

These checks run the stock OCS/ECS machine on the Mac. The photographs
and matching guest programs use the vAmigaTS revision pinned above.
The comparisons below cover features that can be read reliably from the
images. They do not establish cycle accuracy across the entire machine.

### Controller ports

POTGO START now resets four independent counters, allows eight lines for
discharge and then counts horizontal line boundaries. Unconnected inputs
continue counting modulo 256. Driving a pin high stops its counter.
An external read hook can still supply its own POTxDAT values.

The [port 0 program](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Mainboard/Ports/POT/cmp0lo/cmp0lo.s)
compares the counter against the beam line minus eight. Both low-byte
tests and the port 1 high-byte test now produce a green field. The
decoder requires more than 85% of the central area to agree. Reads that
straddle a line boundary can still produce short stripes. Their precise
phase, external analogue charge rates and real paddles remain unverified.

### Paula audio DMA

The stock channel now uses its first DMA slot to signal startup and
the following grant to load the first playable word. The period timer
can repeat a latched word when playback outruns DMA. The low-byte
transition no longer reads Chip RAM outside the assigned slot. A length
reload arms the interrupt for the word boundary. The state transitions
were checked against the [WinUAE audio model](https://github.com/tonioni/WinUAE/blob/master/audio.cpp)
and the pinned [dmatim3 program](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Paula/Audio/timing/dmatim3/dmatim3.s).

The decoder measures the vertical extent of white and cyan interrupt
stripes across the centre and right side. After normalising to 800 × 600
it bridges gaps of at most two rows and classifies up to four lit rows
as short. The photograph and corrected capture have 15 alternating
short and long groups before the dense tail. The old capture had ten
groups. This check does not compare the dense tail or every DMA slot.

### Nested interrupts

In [basicint6](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Paula/Interrupts/basicint/basicint6/basicint6.s)
the Copper raises level 4, varies the delay to level 5, then masks the
sources at the end. Immediate pin deassertion lost the final level 5
interrupt on alternate fields. For a Copper INTENA write that masks the
level already visible to the CPU, keep that level on the pins for four
colour clocks. The mask register still changes immediately. Requests
cancelled before reaching the pins remain cancelled.

The first white tick of the Copper ruler is the origin. Adjacent ticks
span eight colour clocks. The maximum error across all 17 level 5
white pulse centres fell from 6.9 to 1.2 colour clocks at field 520.
The regression limit is two colour clocks per pulse. The four-clock
delay is empirical and does not certify every interrupt source.

### Focused Mac rerun

All five profiles matched on each field from 518 to 522. For the field
520 check, use the same host, ROM and cache as above.

```sh
python3 -B benchmarks/corpus000.py "$cache" "$(mktemp -d)" \
  --host "$host" --rom "$KS13" --fetch --jobs 4 --strict \
  --baseline benchmarks/corpus000-frames.json \
  --profile ecs/Mainboard/Ports/POT/cmp0lo \
  --profile ecs/Mainboard/Ports/POT/cmp1lo \
  --profile ecs/Mainboard/Ports/POT/cmp1hi \
  --profile ecs/Paula/Audio/timing/dmatim3 \
  --profile ecs/Paula/Interrupts/basicint/basicint6
```

### Regression results

The full Mac run completed 1,879 profiles. With the new feature checks,
317 matched, 200 supplied measurements, 1,362 require review and none
had a decoded mismatch. A second run of the 167 Mainboard/Ports,
Paula/Audio and Paula/Interrupts profiles reproduced every captured
frame hash. The 24 hashes changed from 367b5df cover 16 POT screens,
seven audio timing screens and basicint6. Of those, 19 remain visual
checks. Retaining their current hashes records repeatability only.

The native bus, stock machine and media tests passed. Two 880-field
State of the Art runs produced identical non-silent 48 kHz PCM over
846,146 stereo frames. This compares the Mac runs to each other.
The CM5 stock kernel cross-built on the Mac. No physical CM5 tests were run.
