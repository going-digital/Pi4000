# WP58 — Copper WAIT and SKIP timing

The stock OCS/ECS machine now gives WAIT and SKIP two comparison stages
after fetching the instruction. A bitplane fetch can delay either stage.
The stages do not read Chip RAM. The accelerated AGA scheduler retains
its previous behaviour.

A true SKIP suppresses the following legal MOVE. The trace shows its
second fetch as COPNOP ($1FE), so it cannot be mistaken for an INTREQ
write. A WAIT or SKIP still runs, and an illegal destination still stops
the Copper. A CPU list strobe cancels a pending skip and stale wake delay.
When a blitter wait ends, the Copper checks the masked beam again. If
the vertical byte has wrapped, it can be too early to continue.

## Running the tests

Use the [Mac stock host](A500.md), Pillow, Kickstart 1.3 and a new output
directory. The first run can fetch the files in the [pinned manifest](../benchmarks/copper000.json)
from [vAmigaTS](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus/Copper).
Omit `--fetch` to run offline with that cache.

```sh
ctest --test-dir "$build" --output-on-failure
python3 -B -m unittest discover -s benchmarks
python3 -B benchmarks/copper000.py "$cache" "$out" --fetch \
    --host "$build/a500" --rom "$ROM" --jobs 3
```

The 15 unlabelled PNG references run on both PAL OCS and PAL ECS.
Eight photographs labelled A500 ECS run on ECS alone. Each run includes
the [DMA audit](AgnusDMA.md) for field 520. The native tests also check
NTSC, CPU list changes with DMA suspended, and a blit crossing line 255.

## Mac results

All 38 cases passed. On the previous build, nine of the 23 ECS comparisons
failed. The table lists the differences detected by the new checks.

| Disks | Observed change |
| --- | --- |
| copskip1, copskip2 | Consecutive COLOR00 writes are now 12 colour clocks apart with four planes and 16 with five. |
| copskip3, copskip4 | The thin red line returns and the protected MOVE stops on green. |
| copstrt1 | The initial SKIP suppresses red at $0A. The $0C control still shows red. |
| copwait3, copwait4, copwait9 | Repeated WAITs under five-plane contention produce longer stripes. |
| waitblt5 | The post-wrap colour write moves from line 260 to 280 ($100 + $18), restoring the lower band. |

Stripe comparisons allow the larger of two pixels or 13% of the measured
width for different crops and filtering. Other tests classify bands or
pulse lengths. Exact trace positions in the runner are emulator regression
checks. The images cannot establish every bus cycle.

The 22-screen suite needed one new baseline. The timing9 bars moved
when the Copper began rechecking WAIT after blitter completion. The
original A500 photo shows the same stepped groups, with differences at
individual endpoints. The three State of the Art frames retained their
hashes through the final card at field 12600.

Physical CM5 tests, original bus traces, end-of-line bus denial, and
precise COPJMP races with DMA toggles remain open.
