# WP57 — Agnus bus arbitration

This covers the stock 68000 OCS/ECS path on the Mac and in the opt-in
CM5 stock kernel. The accelerated AGA machine keeps its existing scheduler.

## What to check

Each colour clock has one owner or is free. At the start of a line, refresh
uses horizontal positions 3, 5, 7 and 9. The current DD model requests
words at 11 and 15. Audio requests use odd slots 17–23, then sprites use
odd slots 25–55. Idle channels release their slots. The bitplane sequencer
runs before the Copper and blitter. A pending CPU transfer retries every
two 68000 clocks. Three denials by the blitter let the CPU through unless
BLTPRI is set. ROM and CIA accesses follow separate paths.

BPLCON0 changes reach the fetch sequencer four colour clocks later.
A fetch group can cross horizontal wrap. Its outstanding reads, pointer
increments and modulo occur in the following line. The scanline renderer
takes a preview of the last overscan pixels at wrap. Writes between that
preview and the real grant can still make those pixels differ from bus
data. The disk model leaves the middle disk slot free and lacks a full
FIFO model.

The blitter now waits two available cycles at startup. Idle phases allow
CPU access. Higher priority DMA can delay those phases. See the
[hardware manual](https://www.amigarealm.com/computing/knowledge/hardref/ch6.htm)
and [WinUAE blitter timing notes](https://github.com/tonioni/WinUAE/blob/master/blitter.cpp)
for the scheduling references.

## Reproduce on the Mac

Build the [stock host](A500.md), install Pillow and supply Kickstart 1.3.
Use a fresh output directory. Omit `--fetch` for offline repeats with the
same reference cache.

```sh
ctest --test-dir "$build" --output-on-failure
python3 -B -m unittest discover -s benchmarks
python3 -B benchmarks/agnus000.py "$cache" "$out" --fetch \
    --host "$build/a500" --rom "$ROM" --jobs 3
```

The [manifest](../benchmarks/agnus000.json) pins 22 disks and 27 A500
photos by Git object ID from [vAmigaTS](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus).
Each case writes a screenshot, log and field 520 CSV. The audit checks
unique ownership, clock and beam agreement, all 1,252 PAL refresh slots,
legal fixed slots, and WAIT causes and retries. See [trace format](A500.md).
The host also checks for conflicting grants throughout the run.

## Mac results

* All 27 field audits passed. The 16 ECS bususage cases each produced
  472 transfers per enabled channel and zero per disabled channel.
  The other 11 checks cover dmaoff1 on ECS and ddf1–4 and dmaslots on
  both OCS and ECS. Those 11 use trace checks only.
* All 16 bususage images agreed with the photographs on whether the
  longest yellow pulse was at least 100 pixels after scaling to 800×600.
  With all channels enabled it went from 20 to 344 pixels, matching the
  344-pixel reference. Individual edges still differ. For example case
  14 measured 240 pixels against 285 in the photograph. This distinguishes
  short from prolonged contention without claiming cycle-exact timing.
* The changed blitter startup and phase order moved the timing9 colour
  bars. Its updated hash is an emulator regression baseline. The other
  21 matrix images retained their hashes, including the final State of
  the Art card. The separate 12 probe runs and 72 earlier reference
  comparisons also passed.
* AddressSanitizer and UndefinedBehaviorSanitizer passed the native
  tests and ECS dmaslots run. Both CM5 kernels built. The stock boot
  checks ran in Unicorn on the Mac. Physical CM5 timing and original
  Amiga bus traces remain unverified.
