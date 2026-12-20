# Measuring Emu68 on CM5

These experiments are opt-in for the BCM2712 virtual AGA build. Leave all
four switches off for the compatibility build. See [CM5 bring-up](CM5.md) before using storage on a new board.
The commands below only build kernels. Each build replaces the same local image.

## Compare two builds

```sh
scripts/test-cm5-perf.sh
PI=5 CM5_PERF=ON bash scripts/build-kernel.sh
cp work/build/Emu68-pi5.img work/build/reference.img
PI=5 CM5_PERF=ON CM5_REVALIDATE=ON CM5_CODEGEN=ON CM5_VIDEO=ON bash scripts/build-kernel.sh
cp work/build/Emu68-pi5.img work/build/candidate.img
```

| Switch | What changes | What to check |
| --- | --- | --- |
| `CM5_PERF` | Samples the live 68k instruction counter at frame epochs. Adds guest MIPS (M) to the HUD and emits roughly one CM5 line per second through kprintf and the existing logger. | Keep this setting identical across comparisons. Counting dispatcher hits and printing results cost time. |
| `CM5_REVALIDATE` | Saves the first stale PC match during the hash lookup. An exact key still wins. A block wholly in fixed Kickstart ROM can advance directly from the previous epoch after a frame request if both JIT controls match. | Check ROM-heavy workloads and self-modifying RAM. Disable for remapped ROM. |
| `CM5_CODEGEN` | Uses rising edges to recognise AArch64 logical immediates. For larger BRA, BSR and Bcc PC adjustments up to ±0xffffff it emits one or two non-flag-setting W-register immediate instructions. | Compare translation time, branch-heavy integer loops, signed displacements, calls and returns. Larger adjustments use the original materialisation sequence. |
| `CM5_VIDEO` | Uses NEON to copy converted rows to uncached display memory. Both paths reuse a converted scanline for repeated rows. | Compare display time, borders, tearing, interlaced fields and zoom changes. Arbitrary zoom retains the original 16.16 sampling. |

## Chip RAM and self-modifying code

On CM5, code in the low 2 MiB uses Emu68's checked dispatcher even when
the guest enables its instruction cache. Every entry checks the translated
unit against guest memory. This includes consecutive calls to the same PC.
ROM and Fast RAM keep their existing fast lookups and frame invalidation.
Expect extra verification work on Chip RAM code when comparing profiles
from before and after this change.

State of the Art writes coordinates into immediate operands a few
instructions ahead and reuses the routine many times in one video frame.
A check at block entry alone missed writes inside the same block. An
absolute short or long MOVE from Chip RAM code to a Chip RAM address now
ends the translation after the store. The next dispatch sees the new
operands. This covers that store pattern. Indirect stores within one
translation can still require a guest cache flush.

### Reproduce the vector regression

Build the small AmigaDOS test with
`vasmm68k_mot -m68000 -Fhunkexe -o PatchTest tests/cm5_chip_patch.s`.
Run PatchTest with caches enabled. Its Chip RAM code patches a later
immediate 127 times. Return code 20 indicates stale code, 0 indicates
success.

For a visual test boot the State of the Art ADF in DF0 on PAL with
hard disks disabled. Follow the opening hands through the silhouettes,
then check the alternating warm and blue dancers and the blue patterned
background. Look for horizontal bands running out to the edge, missing
limbs and displaced triangles. Continue through the SKID ROW end card.
The demo has no AmigaDOS return marker. A steady framebuffer copy rate
alone cannot validate the picture.

## First measurements on the IO board

1. Use the same firmware, ROM, test disk, display mode, cooling and clock.
   Keep the CPU speed limiter off for throughput tests. Start with the
   existing translation defaults. For a separate experiment vary Emu68's
   existing command-line options one at a time, for example `ICNT=128`
   versus `ICNT=256` for instruction depth or `IRNG=4096` versus
   `IRNG=8191` for the branch inline range.
2. Capture the debug console or use the existing `amiga/sys/log.txt` logger
   on test media. Save each run separately. Measure boot separately from
   steady state. For each workload record 10 warm-up samples followed by
   60 samples, repeat three times and alternate build order.
3. Run the same CPU benchmark, Workbench window redraw and PAL scrolling
   scene. Include Turrican 3 voice fades or another self-modifying mixer
   when audio becomes available. Check for stale instructions, crashes,
   visual corruption, frame gaps and throttling. Repeat with each switch
   alone before attributing a gain.
4. Compare the logs with `scripts/cm5-report.py --skip 10 reference.log candidate.log`.
   Confirm any gain again with profiling disabled using external timing.

Each line covers the preceding `ms`. Counts are dispatcher events, excluding
directly chained jumps. `last`, `lru`, `hash` and `rom` are fast paths.
`epochs` counts observed frame requests, which can coalesce. `verify`
includes uncached checks and `rejected` counts failures. `translate` counts
translation requests. The three `_us` fields are cumulative elapsed times
for those checks, translation and framebuffer presentation respectively.
Presentation includes cache maintenance. `frames` counts framebuffer copies,
which can differ from physical refreshes. Timings on different cores can
overlap. Samples are approximate across cores. Discard intervals spanning
resets or pauses. MIPS can be zero when frame requests stop.

The host test decodes generated PC updates, checks all 1,302 legal logical
masks and random words, tests ROM eligibility and compares complete output
buffers including padding. Host CPU timings exclude cache maintenance and
scanout. They cannot predict the speed of the CM5 or validate boot.

See the [benchmark suite](../benchmarks/README.md) for pinned downloads, AmigaDOS launchers and per-run CSV reports.

For Mac preflight checks, run `scripts/test-cm5-perf.sh --copperline BenchBoot Kickstart.rom results` with a freshly prepared system. See the [Copperline regression guide](../benchmarks/README.md#copperline-regression-on-macos).
