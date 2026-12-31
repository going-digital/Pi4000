# WP55 and WP56 — PAL A500 hardware references and 68000 faults

## Reproduce on Mac

Follow [Host000](Host000.md) to build the host. Install Pillow for Python
3.10 or newer. KS13 must point to a local 256 KiB Kickstart 34.005.
Use a new output directory for every invocation. The optional fetch
downloads only selected upstream inputs and checks their Git blob IDs.
Without --fetch the run stays offline.

```sh
python3 -B benchmarks/vamiga000.py "$VAMIGATS" "$work/qualification" \
    --host "$work/run/build/a500" --rom "$KS13" --jobs 3 --fetch
python3 -B benchmarks/vamiga000.py "$VAMIGATS" "$work/exceptions" \
    --host "$work/run/build/a500" --rom "$KS13" --category CPU/Exceptions
python3 -B benchmarks/vamiga000.py "$VAMIGATS" "$work/catalog" --inventory
python3 -B -m unittest discover -s benchmarks
```

Inventory scans local files and groups disks by directory, category and
photographed A500 family. The full [pinned tree](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8)
contains 2,204 ADF directories. The filename filter found 1,520 with
candidate photos. Those counts measure discovery only. The reviewed
[manifest](../benchmarks/vamiga000.json) covers 64 distinct disks.
It excludes the 68010-only addrerr37 and addrerr38.

A run captures field 520, a CSV trace and telemetry for each profile.
Results record relative input paths and frame hashes. An ambiguous
reading, failed boot, changed input, empty selection or mismatch fails
the run. New disk families need a decoder before inclusion.

## Results

| Check | Matched | Evidence and scope |
|---|---:|---|
| Exception screens | 52/52 | A500 ECS photographs and guest self-test background, with a visible results column |
| Beam registers | 8/8 | 16 bars per photograph, framebuffer and final CPU read, OCS and ECS |
| IPL charts | 4/4 | Presence of right-hand yellow pulses in nine blocks per photo |
| VHPOSR sequences | 8/8 | 16 CPU reads per run against the disk author's assembly tables, OCS and ECS |

The last eight comparisons use source expectations. Only the other 64
use photographed outcomes. The photograph checks do not establish every
pixel position, register value or bus edge. Camera geometry and the
specific test layouts limit the decoders to the pinned files.

The OCS profile uses 8371 and 8362 with 512 KiB Chip RAM. ECS uses 8372A
and 8373 with 1 MiB Chip RAM. The exception tests also use 512 KiB slow
RAM. In addrerr30 and addrerr31 the uninitialised A4 value inherited
from Kickstart changes from $5c40 to the photographed $1558 with this
expansion. The memory setup is inferred. No registers are seeded to make
the tests pass. Family labels alone cannot confirm chip stepping.

## Timing and exception corrections

* At horizontal position zero VPOSR and VHPOSR still return the previous
  line's vertical count. DMA continues on the new line. At position five
  the new vertical count is visible. The intervening boundary still
  requires finer hardware probes.
* CPU and Copper INTREQ writes update the register before the CPU sees
  the new interrupt level. Four colour clocks was the shortest tested
  delay matching all four beam sequences. Five also matched those
  sequences. This is an empirical model for rising requests. Other
  interrupt sources and deassertion need separate measurements.
  The change fixes the premature level-5 acknowledgement in interrupt3
  and interrupt4. The basicint1 regression hash changed on both profiles.
  The corrected first row has only the white bar as in the
  [reference image](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Paula/Interrupts/basicint/basicint1/basicint1_A500_ECS_68000.JPG).
  Bar endpoints and the last split remain unqualified.
* The machine runs the pinned Moira DEFAULT behaviour. In addrerr11 a
  faulting MOVE.W source must leave A4 unchanged. In
  [addrerr25](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/CPU/Exceptions/StackFrame/addrerr25)
  even DEFAULT advanced the odd CMPM.L source by two. The adapter undoes
  this adjustment at address-error entry. Recheck the correction on
  Moira upgrades. A destination fault still preserves a completed source
  increment.
* Set A500_TRACE_EXCEPTIONS=1 together with A500_TRACE to log vector
  reads, acknowledgements, IPL transitions, writes around the test
  stack at $7ff00 and selected custom registers across the entire boot.
  Ordinary A500_TRACE_FRAME still selects a full single field.

The MAME reference build passes all 317,500 vectors. Running the same
corpus through the machine adapter yields 6,809 disagreements, with
6,145 state and 2,364 bus differences overlapping. The 115 additional
state differences relative to upstream DEFAULT are all in the CMP.l
group containing CMPM.L. All total clock counts and final queues agree.
Neither model is an independent physical CPU trace. DBcc and JSR fault
PCs, MOVEM ordering, TAS on shared memory, signal timing and silicon
revisions remain open. CM5 performance and hardware playback also
require board tests.
