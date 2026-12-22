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
   on HDMI0. Check for stale instructions, crashes,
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

## WP84 translated 68060 measurements

Build the same AmigaDOS executable for both CPU profiles.

```sh
vasmm68k_mot -quiet -m68040 -Fhunkexe -o Speed tests/cm5_speed.s
```

Run `Speed >RAM:ticks.txt` and check the return code is zero. Each of three
lines now contains six hexadecimal values. Divide the last five by the first
(E-clock Hz) for seconds. The loops check integer arithmetic, alternating
branches, exact FP additions and a 512-instruction load/store and arithmetic
body repeated 1,000 times, and a later register-only test with eight
consecutive ADDQ instructions per iteration. Timings include interrupts and loop setup.
The mixed loop exposes repeated code eviction even when short loops fit.

CM5 IO Board with fan, USB RAM boot, serial profiling, stock Kickstart
3.1.4, 68060.library 47.2 and mmu.library 47.12, TC $8000, strict FP.
Median milliseconds over three samples per configuration, lower is better.

| Translation cache | Integer | Branch | FP | Mixed |
|---|---:|---:|---:|---:|
| 64 direct slots | 206.669 | 241.446 | 79.795 | 352.759 |
| 16,384 slots, four ways | 207.776 | 240.685 | 78.284 | 147.311 |
| 64 direct slots with ARM probe and copy changes | 177.125 | 202.669 | 66.861 | 331.477 |
| Four ways with ARM probe and copy changes | 177.929 | 202.930 | 66.699 | 123.325 |

Each pair used a temporary switch between lookup policies within one boot.
Both used the new packed allocator and translation counters. The first row
reproduces the old indexing policy with the new allocator. The 060 kernel
reserves up to 4 MiB of JIT space on demand and falls back to smaller
allocations under memory pressure. It discards all translated entries on
arena wrap. Every hit still fetches and checks the current guest instruction
bytes. ARM permission probes are separate for reads and writes and expire
when the kernel changes the ARM memory map.

The 68060 ADoom run was stopped before completion. These microbenchmarks
cannot establish game FPS. At this stage the MMU path saved context, dispatched
and checked for faults at single-instruction granularity. The identity
JIT can run whole blocks. HDMI refresh counters measure display updates
independently of game progress.

The 68040 control with TC zero passed CheckCore, Speed and LoadWB. Its
branch loop reported only 103, 26 and 25 guest ticks for 200,000 iterations.
Treat these as guest counter observations only. Do not infer a wall-clock
ratio between CPU models until the short loops are independently timed
using the ARM counter. The same limitation applies to absolute 060 rates.

## MMU-aware blocks

Same CM5 and libraries as above. The test kernel ran Speed first with
block selection suppressed in m060_prepare, then with selection enabled,
using the same cache allocator and strict FP mode. No change to guest
MMU state. Each column is the median of three guest E-clock samples in ms.

| Loop | Single | Blocks |
|---|---:|---:|
| Integer | 192.172 | 82.857 |
| Branch | 219.389 | 200.081 |
| FP | 70.738 | 71.165 |
| Mixed | 127.089 | 104.341 |
| Eight register additions | 190.695 | 62.597 |

A temporary harness also sampled CNTVCT_EL0 at 54 MHz on the startup
script marker and the first result write. The complete three-round run,
including command launch, took 2553.044 ms and 1717.300 ms respectively.
The instrumented build checked the exit PC of over 1.5 million blocks.
The FP difference was under 1% in this run. Timing variability and run
order limit conclusions about small differences. These are synthetic
workloads. Game performance with the MMU active remains unmeasured.

Run `bash scripts/m68060/test-host.sh` on Apple silicon for the translated
prefix, code modifications, cache invalidation, protected split write,
exception frame and RTE tests with both guest page sizes.
