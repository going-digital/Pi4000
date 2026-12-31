# WP65–75 — Stock OCS and ECS accuracy

This report covers the Mac host and cross-built CM5 kernels. The hardware
references are photographs and published test expectations. No physical
CM5 or original Amiga was connected. Cycle accuracy remains open.

## Timing and CPU

* **WP65** measures the eight ECS irqtim disks in the
  [blitter suite](Blitter000.md). CPU writes can fall between Copper slots.
  The 21 ruler marks span 160 colour clocks. Each of the seven groups has
  15 bars. Endpoints at or beyond the 800-pixel raster limit are censored.
  A Copper launch now carries its origin through the interrupt pipeline.
  Three clocks from request to pin gave the best total absolute error
  among the tested fixed delays from zero through four. CPU launches
  retain four clocks. This is an empirical rule. The regression limits
  cap aggregate error and clipping per disk. Seven disks still disagree.
* **WP66** adds a photograph check for the yellow, red, magenta and cyan
  regions of dmaoff1 alongside the [27 DMA audits](AgnusDMA.md).
  The DMA disable pattern survived the changed interrupt timing.
  Precise wedge endpoints, bususage widths and idle-slot timing remain open.
* **WP67** applies the previous-clock busy sample to SKIP as well as WAIT.
  Native tests suspend a partially read MOVE at line end, issue COPJMP2,
  change the pointer and resume on the next line in PAL and NTSC.
  The [38 Copper cases](Copper000.md) passed. Last-slot denial and
  simultaneous strobes on original chips still need measurements.
* **WP68** classifies all machine-adapter differences below. The Amiga
  address-error policy remains enabled. [52 exception screens](Reference000.md)
  matched. Physical fault frames and MOVEM bus ordering remain open.
* **WP69** removes cancelled pending interrupt levels and preserves the
  lower deadline when a higher level goes away. Tests exercise overlapping
  level 5 and 6 requests and cancellation. Exact CIA and acknowledge
  phases need simultaneous chip-bus and IPL traces.

### Interrupt timing measurements

Only compare rows with a visible end in both builds. This leaves 828
of 840 rows. The latest build by itself has 830 visible ends. Error
is the sum of absolute differences in colour clocks after rounding each
photographic endpoint. The same photographs were used for calibration.

| Channel mask | Common rows | WP64 error | WP65 error |
|---|---:|---:|---:|
| 0 | 105 | 189 | 0 |
| 1 | 105 | 329 | 224 |
| 2 | 105 | 397 | 229 |
| 3 | 104 | 311 | 206 |
| 5 | 104 | 376 | 261 |
| 7 | 100 | 282 | 202 |
| 9 | 105 | 362 | 238 |
| 15 | 100 | 238 | 164 |
| All | 828 | 2484 | 1524 |

Exact end matches increased from 92 to 132. The separate WP64 timing
suite retained all 840 matching edge pairs.

### Reproduce the CPU classification

Use the [pinned Moira checkout](Host000.md) and a fresh release build.

```sh
cmake -S scripts/m68000 -B "$work/machine" -DMOIRA_DIR="$moira" \
  -DSST_REFERENCE=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$work/machine" --target vectors00 -j4
SST_DIFFERENCES="$work/differences.csv" "$work/machine/vectors00" \
  "$moira"/Tests/ThirdParty/SingleStepTests/m68000/v1/*.json.bin >"$work/groups.csv"
```

The machine run returns 1 when differences are present. The separate
SST_REFERENCE=ON build matched all 317,500 vectors. The machine run
agreed on every clock count, prefetch queue, final PC, SR and stack
pointer. The register mask uses bits 0–7 for D0–D7 and 8–14 for A0–A6.

| Disjoint class | Cases | Observation |
|---|---:|---|
| Address error, state only | 4,445 | Exactly one address register differed |
| Address error, state and bus | 1,700 | Memory differences in DBcc, JSR and MOVEM frames |
| Bus only | 664 | MOVEM.L with matching final state |
| All disagreements | 6,809 | No CPU semantics changed to force agreement |

## Display, I/O and chip revisions

* **WP70** captures all six held bitplane words at each BPL1DAT strobe,
  including values loaded by DMA. Same-resolution manual words can
  replace a word on a DMA line without moving the pointers. Native tests
  check the pixels on both sides. Mixed-resolution strobes, repeated
  window openings and subpixel timing remain open.
* **WP71** separates sprite position extensions on mixed Agnus and Denise
  boards. All four combinations check the first and last collision pixels.
  The 48 sprite runs retained their hashes. Actual collision latency,
  clipping near blanking and DDF boundaries still need measurement.
* **WP72** adds CNT rising edges, gated timer B, serial input and buffered
  timer-driven output, falling-edge FLAG and raw key injection. The
  keyboard helper sends a complete byte synchronously. Physical keyboard
  handshake timing, timer pipeline details and USB routing remain open.
* **WP73** attaches volume and period words to the next channel, latches
  manual sample words and divides a boundary clock between adjacent PCM
  samples. A constant signal remains constant in PAL and NTSC.
  Two 880-field State of the Art captures matched over 846,146 stereo
  frames. This measures repeatability. Analogue filtering, independent
  waveform comparison and HDMI synchronisation are still outstanding.
* **WP74** allows an explicit writable Mac DF0 copy. Blank outer cylinders
  prevent out-of-image reads and writes. Protected media still consumes
  write DMA. Native tests exercise 544-word sector transfers, protection,
  WORDSYNC and DSKBYTR. The DD model still moves two words per line.
  Motor timing, rotational phase, bit-level sync and nonstandard tracks
  need further work. The CM5 stock loader stays read-only.
* **WP75** decodes both CIA byte lanes at BFCxxx and independently gates
  horizontal sprite phase and extended vertical comparisons. Existing
  register and open-bus probes pass. Undocumented read strobes, floating
  bus decay and silicon stepping remain open.

## Mac capture and writable media

Use new output paths. The input ADF remains unchanged. The host saves
the decoded image on normal completion with disk DMA idle. Incomplete
transfers, nonstandard MFM data and uncommitted sectors cannot be
recovered from this copy. Use the default protected mode for originals.

```sh
"$host" --save-adf "$work/output.adf" "$KS13" "$work/end.ppm" 900 "$disk"
for pass in 1 2; do
  A500_PCM="$work/$pass.raw" "$host" --slow "$KS13" "$work/$pass.ppm" \
    880 "$SOTA" 2>"$work/$pass.log"
done
python3 -B benchmarks/paula000.py "$work/1.raw" "$work/1.log" "$work/2.raw"
```

PCM is native signed 16-bit interleaved stereo at 48 kHz. The comparison
requires aligned captures and reports the first differing stereo sample.
Use [A500](A500.md) and [StockCM5](StockCM5.md) for the broader suites.
