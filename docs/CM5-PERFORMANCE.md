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
workloads. See the WP140–142 short ADoom comparison below for MMU game measurements.

Run `bash scripts/m68060/test-host.sh` on Apple silicon for the translated
prefix, code modifications, cache invalidation, protected split write,
exception frame and RTE tests with both guest page sizes.

## WP140–142 short Wi-Fi CPU comparisons

Use a paired CM5 running the managed recovery image with BenchBoot,
the stock Kickstart and ADoom already installed. Supply the same shareware
Doom 1.9 IWAD on the build host. For the mmu profile, P4_LIBS must point
at the prepared directory containing 68060.library and mmu.library.
Keep generated job headers, images and local library files private.
The jobs use a RAM sector overlay and replace the signed eMMC trial slot.

```sh
export P4_WAD=/path/to/doom1.wad P4_LIBS=/path/to/Libs
for profile in 040 060 mmu; do
  python3 -B tools/lab/cpu_check.py --host "$CM5" --country GB \
    --profile "$profile" --output "cpu-$profile" || break
done
```

The 040 and 060 control profiles require a clean BenchBoot installation
without MMULib. The bare 060 runs CheckCore and Speed only. ADoom on
this configuration raised Amiga error #8000003D (vector 61). It needs
an installed software support package. The control does not disable
protection underneath an active AmigaOS MMU setup.
The mmu profile stages the two standard libraries, checks the actual CPU
and TC register, exercises exception handlers and concurrent FP tasks,
then compares singles (1), original blocks (2), WP141 blocks (3),
register blocks with short branches (4) and WP143 (5).
It repeats the probes and short workload after a guest warm reset.
The board returns to recovery between profiles. A warm guest reset keeps
the same board session and overlay. A new trial starts with a fresh overlay.

The short ADoom test verifies the original DEMO3 lump against the host
copy, then supplies an end marker after 70 gametics inside the RAM
overlay. The full timedemo job is disabled for these images. The short
run is sensitive to timer granularity and covers only the opening
segment. Never compare its score directly with WP122/135 full demo3.

Counter deltas bracket a job including shell and OS activity. They count
MMU-path dispatches and instructions selected for execution, including
attempts that may subsequently fault. A control exception and an unexpected
exit from a translated block have separate counters. Absolute timings
also include the instrumentation overhead. The normal build omits these
counters and the runtime mode selector.

The updated translator includes register-direct unary operations, byte
and word arithmetic, shifts and extensions in bounded blocks. An unchanged
multiword instruction or full block in ordinary RAM can check its remaining
bytes together after the first translated fetch. Changes fall back to
prefix decoding. Device fetches and crossings of 4 KiB boundaries retain
per-word checks. The guest page protections, trace checks and checkpoint
before faultable memory accesses still apply.

### CM5 IO Board results

The final signed trial used stock Kickstart, 68060.library 47.2,
mmu.library 47.12 and TC $00008000. The opening 70 gametics at
320×200 with sound effects off took 536 realtics with singles,
461 with the original blocks and 412 with the updated blocks.
The 040 control took 90 realtics. The bare 060 passed the core and
speed checks but could not complete the timedemo without software
support. No bare 060 frame rate is available.

| Dispatch | Integer ms | Branch ms | FP ms | Mixed ms | Register ms | Short ADoom fps |
|---|---:|---:|---:|---:|---:|---:|
| Single | 194.11 | 224.01 | 71.59 | 127.79 | 194.00 | 4.57 |
| Original blocks | 87.29 | 206.78 | 73.14 | 106.67 | 65.18 | 5.31 |
| Updated blocks | 83.29 | 197.43 | 71.12 | 103.12 | 61.40 | 5.95 |

The timings are medians of the per-job three-round medians (one
single-mode job, two original and four updated, including the warm
reset repeat). The short timedemo improved by 11.9% over the
previous blocks, with a repeat at 5.99 fps after reset. Run order,
cache warmth and the short sample limit precision. Even with that
gain the translated MMU path is much slower than the 040 control
at 27.22 fps. Keep 040 as default. These numbers do not establish
performance over a full demo or with an uninstrumented release kernel.

Before and after a guest reset, CheckCore, CheckReady, Check060,
CheckVectors, CheckTraps, CheckDFP, CheckRound, CheckISP, CheckSwitch
and FPChild returned zero. No unexpected block exits were recorded.
The CM5 returned to managed recovery. A long 060 soak, full application
regression and comparison against physical 060 behaviour remain open.

## Short 68060 comparison after WP142

WP143 compared modes 4 and 5 in a single Wi-Fi trial. WP146 changes
`--compare` to modes 5 and 6. Use `--faults` instead with a new output
directory for an isolated [Fault060](68060.md) test and one speed and
ADoom sample. The latter requires an idle disposable guest. It temporarily
changes the guest DTT and vector table and refuses active DTT mappings.
The existing trial RAM overlay isolates all AmigaDOS changes.

Mode 4 probes the current address translation cache entry directly for a
single-page access. A hint is never a permission grant. It checks the
active bank size, tag, function code, supervisor rights, write protection
and modified bit. First writes, misses, enabled transparent mappings and
split transfers retain the full path. Physical memory checks still apply.

A bounded register prefix can consume a trailing BRA or Bcc with an
even byte displacement. The current branch word comes from the same
checked 4 KiB RAM window on each dispatch. The prefix must finish
normally before the saved condition codes select the next PC. The next
dispatch independently checks the target. BSR, extension words, odd
targets, trace and restart contexts stay on their existing paths.

### Measurements on the 8 GB CM5 IO Board

| Speed loop | WP141 ms | Current ms |
|---|---:|---:|
| Integer | 83.805 | 44.274 |
| Branch | 200.641 | 142.746 |
| Floating point | 72.523 | 50.918 |
| Mixed | 104.431 | 97.496 |
| Register | 62.467 | 42.915 |

These are medians of two WP141 and three current job medians. Each job
runs three rounds. The loop scores include dispatch and loop control.
The matched 70-gametic ADoom segment reached 5.78 fps in mode 3, 6.30
in mode 4 and 6.27 in mode 4 after a warm guest reset. The same ten
compatibility checks passed before and after reset. No unexpected prefix
exits were observed. This short run measures the combined changes and
does not predict the full demo rate.

The separate fault trial observed five access errors for protected byte,
word, long, odd word and odd long writes. Every frame had format/vector
0x4008 with zero PC and address deltas and the expected fault status.
The SIZE fields were 1, 2, 0, 2, 0 in the project's MMULib-compatible
encoding. This verifies emulated behaviour, not independent 68060
silicon equivalence.
The guest then completed Speed and the same ADoom segment at 6.27 fps.

## WP143 — memory instructions at block entry

Mode 5 allows a one-word MOVE, MOVEA, TST or memory-source integer
operation (OR, SUB, CMP, AND, ADD) at the start of a checked block.
The effective address can use indirect, postincrement or predecrement
addressing. The rest of the block remains register-only with an optional
short branch. A second memory instruction starts a new checkpoint.

The data ATC must already cover the complete operand with the correct
permissions in ordinary RAM. The selection check never walks page tables.
Stores require a modified page distinct from the code's physical 4 KiB
page. The low 2 MiB logical code aperture retains the MOVE emitter's
store barrier. Every dispatch rechecks eligibility, including cached
translations. The original gateway still checks the actual transfer.
A fault restores the entry registers and PC before delivering the frame.
No later instruction in the block can issue a data access or trap.

Run `bash scripts/m68060/test-host.sh` on Apple silicon. The block
fixture compares native execution with single stepping on both page
sizes, checks physical aliases and split transfers, and revokes write
permission between selection and execution. It verifies the fault PC,
address, unchanged memory and registers, then repairs the mapping and
resumes through RTE.

### Short CM5 Wi-Fi comparison

On the 8 GB IO Board, the same trial image ran Speed in order 4, 5,
5, 4, then 5 after a warm guest reset. Values are medians of the job
medians in milliseconds. Lower is faster.

| Loop | Mode 4 | WP143 |
|---|---:|---:|
| Integer | 44.015 | 43.865 |
| Branch | 140.813 | 142.422 |
| Floating point | 50.733 | 50.902 |
| Mixed | 97.684 | 80.909 |
| Register | 42.941 | 42.742 |

Mixed took 17.2% less time. The branch median rose by 1.1% with
overlapping job ranges. The short ADoom segment took 391 realtics
(6.27 fps) in mode 4 and 388 (6.31 fps) in mode 5 both before and
after reset. Three ticks is a small difference on a single segment.
Whole-job MMU dispatches fell from 78.60 million to 76.92 million
before reset. These counts include startup and cannot be compared
directly to sampling only the timed part of the game.

All ten compatibility checks passed before and after reset. There
were no unexpected block exits or throttle flags during the comparison.

The separate mode 5 `--faults` trial passed all five protected writes
with format/vector 0x4008, the expected PC, address and status, and
SIZE fields 1, 2, 0, 2, 0. This check exercises protected fallback on
the board. The Mac fixture separately exercises a fault after selection.

## WP144 — identity JIT performance ceiling

Use the same managed test board, clean BenchBoot, stock Kickstart and
shareware WAD as for WP140. No guest CPU libraries are staged for these
three profiles. Each command installs a private signed trial and returns
to recovery. Restore the previous trial slot after the comparison.

```sh
for profile in 040 060 peak; do
  python3 -B tools/lab/cpu_check.py --host "$CM5" --country GB \
    --profile "$profile" --rounds 3 --output "identity-$profile" || break
done
```

The 040 control and the experimental 060 `peak` build both run the
same 70-gametic ADoom segment and Speed loops. The strict 060 control
runs Speed only. ADoom requires vector 61 support on a strict 060.
The `peak` build routes wide integer MUL/DIV through the existing native
emitters instead of taking that vector. Its signed and unsigned register
pairs are checked by CheckWide on both timedemo profiles. This change
is confined to a dedicated read-only 060 jobs trial. The normal kernel,
strict 060 control, MMU trials and other vector 61 cases are unchanged.

The guest starts with translation off. No enabled guest mapping is
bypassed. The runner checks the CPU and TC register before and after,
rejects mapped dispatches and validates the core digest. Each Speed job
reports the median of three loop timings. In identity trials, Speed
reads the ARM counter frequency ($DE7FF4) and low 32 bits of CNTVCT
($DE7FF0) through read-only CPU trial registers. Durations use unsigned
modular subtraction. The loop totals include result checks, formatting
of the preceding field and timer access. The guest E-clock sometimes
assigned most of the branch loop time to the following FP loop on the
040. Keep the original E-clock for historical MMU tests and avoid
comparing sub-millisecond measurements across timer types.

The timedemo uses ADoom's 35 Hz realtics and excludes program startup.
Repeats share a boot.

### CM5 IO Board, 8 GB, Wi-Fi, 54 MHz ARM counter

Each loop entry is the median of three job medians in milliseconds.
The last row shows the three separate 70-gametic runs in realtics.

| Test | 040 | Strict 060 | Diagnostic 060 (peak) |
|---|---:|---:|---:|
| Integer | 0.4945 | 0.4957 | 0.4958 |
| Branch | 3.7685 | 2.8066 | 2.8268 |
| Floating point | 0.2282 | 1.3046 | 1.3090 |
| Mixed | 0.4125 | 0.3988 | 0.3986 |
| Register | 0.3401 | 0.3401 | 0.3401 |
| ADoom | 90 / 90 / 90 | Skipped | 90 / 90 / 90 |

Both timedemo profiles achieved 27.22 fps at this timer resolution.
WP143 with MMULib took 388 realtics (6.31 fps) on the same segment.
The difference includes MMU execution, OS support and wide arithmetic
handling. It cannot be assigned entirely to address translation. The
strict control shows a separate cost for repeated FADD.X (5.7 times
the 040 loop time) even with translation off.

This gives a target for a replacement MMU path. Matching the 040 on
this workload is possible under the diagnostic assumptions. Matching
it with MMULib, strict exception handling and permissions remains open.
A target of 85% of 040 throughput allows about 43.2 ms per gametic,
only 6.5 ms above this identity result.

## WP145 — ARM shadow page feasibility

Run on a paired, cooled CM5 with the WP143 inputs. This command
replaces the signed trial slot and uses a RAM overlay for guest writes.
Keep the previous slot image for restoration.

```sh
python3 -B tools/lab/cpu_check.py --host "$CM5" --country GB \
    --profile mmu --shadow --output wp145
```

Only the dedicated `+cpu-shadow` image contains this experiment. CPU0
runs it once before starting the guest. The controller reads a fixed
report over the authenticated lab connection. It accepts no addresses
or page descriptors. A failure rejects the trial and returns to recovery.
The raw report is saved in `shadow.bin`. On success `results.json`
contains counter ticks and median nanoseconds per operation.

### Scope and correctness

The trial uses an empty TTBR0 level-one slot at 448 GiB, outside
the guest's 32-bit address space. It checks the translation granule,
address size and backing pages, then installs two private table pages
for 64 KiB of scratch RAM. Leaf mappings are EL1-only, non-executable,
inner-shareable and write-back cached. Nothing points into live guest
RAM. The root entry is removed, TLBs invalidated and both ends checked
before guest startup.

A private instance of the existing 68060 table walker resolves synthetic
descriptors. Each 4 KiB page gets one ARM leaf and each 8 KiB page gets
two. A read sets used and installs a read-only mapping. A subsequent
write needs an authorised walk and modified-bit update. The test checks
a successful store, write protection, supervisor rejection, missing pages,
an out-of-range backing page and physical remaps. Break-before-make
covers both halves of an 8 KiB page.

One important failure in the initial experiment was assuming the
software address translation cache (ATC) stayed warm after 512 targeted
remaps. Its replacement cursor also evicts unrelated entries. The
fixture now removes those shadow leaves, checks that every displaced
page is inaccessible and refills the working set before each timing
round. This tracks the fixture's fixed 64-slot allocating data bank.
A production design needs explicit invalidation events from the walker
for all banks and sizes, including flushes and changes to MMU controls.

Only two labelled ARM instructions can recover from deliberate faults
on the first shadow address. The test checks the fault address, direction,
syndrome, abort count and original memory. This minimal exception path
does not reconstruct a 68060 exception frame or restart a JIT instruction.
The normal guest probes, Fault060, Speed and short ADoom run afterwards
with the existing software MMU.

### CM5 results and limits

Medians of three rounds on the 8 GB CM5 IO Board at 54 MHz counter
frequency, in nanoseconds per operation. Each read loop sums 262,144
strided volatile 32-bit loads over 64 KiB with a verified permutation.
Each other loop runs 512 operations. Read numbers measure throughput
including loop overhead, not latency of an individual dependent load.

| Operation | 4 KiB guest | 8 KiB guest |
|---|---:|---:|
| Direct RAM read | 0.834 | 0.834 |
| ARM shadow read | 0.840 | 0.840 |
| Software ATC hit and RAM read | 3.626 | 3.607 |
| Targeted flush, walk, remap and verification read | 571.036 | 571.181 |
| Denied store with minimal ARM recovery | 43.367 | 43.367 |

Both completed boots reported 3,076 expected ARM aborts each. Warm
shadow reads were within 1% of direct reads. Changing a mapping was
much more expensive. At 4 KiB, 571 / (3.626 − 0.840) gives roughly 205
reads to cover one complete remap. This is a screening estimate. It
charges all refill work to the shadow, ignores shared software walk
costs and excludes any savings from removing the JIT gateway.

The instrumented ADoom job recorded 24,279,715 data reads, 10,388,422
writes, 46,778 data ATC allocations and 5,291 instruction allocations.
It recorded no explicit flushes or first-write rewalks. Counts bracket
the whole job (20.004 s including startup), not just the timed segment.
There were about 519 reads per data allocation, above the screening
threshold on average. The counters include slow-path operands and do
not measure reuse per page.

Applying the microbenchmark difference to every read gives about 68 ms
over the entire job. Charging a full remap for every data allocation
would cost about 27 ms. This illustrative calculation cannot explain
the roughly 122 ms **per gametic** gap from WP144. The principal
opportunity is keeping the processor in generated code through memory
operations and avoiding repeated checkpoints and register transfers.

The two post-test ADoom checks ran at 6.36 and 6.28 fps with the software
MMU. All normal CPU checks and five protected writes passed on each boot.
These are regression checks. No application ran on the scratch mappings.

### Recommendation

Proceed with a bounded JIT prototype for ordinary aligned Fast RAM
loads. Use a separate virtual address window, retain the software MMU
as the authority, and measure actual gateway exits avoided. Before
allowing stores, provide precise per-instruction recovery and code-page
invalidation. Keep split transfers, devices, Chip RAM, transparent
translations and exceptional cases on the checked path. Separate data
and instruction mappings and supervisor/user permissions must be tracked
across context changes. Do not use the two test fault sites to resume
arbitrary translated instructions.

## WP146 — persistent execution with the 68060 MMU enabled

Mode 6 is the normal CM5 68060 path with translation active. Run the
same MMULib trial with `--compare` for WP143 (mode 5) and WP146 (mode 6),
then `--faults` in a separate directory. The WP145 scratch experiment
keeps its mode 5 measurements. All three require the paired lab setup.

At a checked instruction boundary the dispatcher can retain the guest
registers for up to eight steps. A step is a cached register-only native
block, an even short BRA/Bcc or an aligned MOVE.L (An)[+],Dn. Between
steps the dispatcher checks for pending interrupts and dispatch requests.
It resamples the PC after native code and checks the next instruction
mapping, even on taken branches. Changes to translation controls, trace,
deferred interrupt entry, retries and throttling force checked dispatch.
A negative hint for a recently ineligible PC only skips acceleration.

The direct path uses the existing ARM mapping of guest **physical** Fast
RAM. It never installs WP145 scratch aliases for live guest addresses.
Every fetch and load requires a positive match in the corresponding
instruction or data ATC for the current privilege level and a successful
EL1 read probe in the current mapping generation. The JIT slot must still
be valid, match the physical line and contain identical guest bytes.
A routed memory stub disqualifies a block. No step crosses a 4 KiB page.
The load commits Dn, optional postincrement and flags only after the
read. A miss returns to the standard checkpoint at the unexecuted PC.
All stores, device and split accesses, walks and exceptional paths keep
the existing rollback and retry machinery.

The original counters cover checked dispatch only. CPU monitor subcode
146 separately counts segments, native blocks, direct loads, short
branches and unexpected native exits. These are whole-job deltas including
startup. Speed must run more native blocks than segments, proving at
least one segment executed multiple JIT blocks. CheckPersist tests
postincrement, arithmetic flags, a conditional branch and a modified
instruction in a warmed loop. The Mac tests cover opcode eligibility,
all sixteen conditions and CCR combinations, stale EL1 probes, read vs
write permissions, page boundaries and excluded RAM.

### CM5 Wi-Fi results

The first implementation accelerated the 70-gametic ADoom opening from
387 to 351 realtics (350 after reset). Checking for eligibility at every
PC still cost time. Remembering PCs that require checked dispatch reduced
that cost. The final same-image pair went from 388 to 325 realtics,
6.31 to 7.54 fps (+19.4% using the unrounded timings). Checked dispatches
fell from 77.48 to 59.70 million. Mode 6 retired 14.09 million native
blocks, 2.42 million aligned loads and 5.37 million branches across
13.58 million segments in that job.

The improvement is workload-dependent. Many segments still end after a
single step. Stores, other addressing modes and complex instructions
continue to require checked dispatch. The earlier 68040 result of 27.22
fps remains well ahead. These short tests do not establish long-run
stability or equivalence to physical 68060 silicon.

Both the warm-reset repeat and the separate protected-write trial took
325 realtics. CheckPersist and the existing MMULib probes passed before
and after reset. All five Fault060 frames passed with size fields
1, 2, 0, 2, 0. Both paths reported zero unexpected exits. Peak sampled
job temperature was 49.4 °C. Both trials returned to managed recovery.

Speed timings below are medians of job medians in milliseconds, with
two WP143 runs and three WP146 runs including the warm-reset repeat.

| Speed | Mode 5 | Mode 6 | Time saved |
|---|---:|---:|---:|
| integer | 44.879 | 13.229 | 70.5% |
| branch | 139.372 | 64.699 | 53.6% |
| fp | 51.693 | 43.422 | 16.0% |
| mixed | 79.147 | 52.115 | 34.2% |
| register | 43.256 | 10.979 | 74.6% |

## WP147 — single-access MOVE and MOVEA

Mode 7 is the default for CM5 68060 builds with the MMU active. The
`--profile mmu --compare` trial now runs WP146 (6) and WP147 (7) in
the same image, then repeats mode 7 after a guest reset. Run
`--profile mmu --faults` separately. CPU monitor subcode 147 appends
a direct-store counter to the five counters returned by subcode 146.
The original subcode remains available.

Eligible moves have one register operand and one memory operand:
byte, word or long data transfers with (An), (An)+, -(An) or d16(An).
Address registers support word and long transfers. Same-An auto-update
aliases and two-memory moves take checked dispatch. Displacements are
read from current instruction bytes within the validated page. A byte
transfer updates A7 by two. Narrow Dn writes preserve the upper bits,
MOVEA.W sign extends, MOVEA preserves flags and MOVE preserves X.

### Precise retirement

Each step starts with the current PC and live registers. Address updates
stay local until the access is complete. The data ATC must match the
function code, logical page and privilege level. Stores additionally
require a writable entry with the modified bit already set, and a
successful **write** probe for the translated ARM page in the current
mapping generation. A read probe cannot grant write permission.
Unaligned accesses, first writes needing descriptor updates, transparent
translations, devices, active invalidation callbacks on writes, pending
retries and permission misses fall back before any architectural change.

An eligible store performs one aligned Fast RAM write. No subsequent
guest access can fault within that instruction. The next step checks
current instruction bytes again, including through physical aliases.
No deferred store queue or rollback of a completed store is required.

### Checks

CheckPersist modifies a warmed opcode via an indirect byte store and
checks partial-register loads, MOVEA.W flags and sign extension, stack
byte updates, predecrement and displacement addressing. The Mac harness
compares all 65,536 primary words with independently constructed encodings.
The RAM test exercises first-write, write-protected, supervisor-only,
transparent, stale-generation and remapped entries with warm host tags.
Fault060 exercises the checked MOVES exception path using a protected
transparent mapping. It does not independently fault an ARM store.

### CM5 Wi-Fi results

The paired 70-gametic ADoom run improved from 328 to 291 realtics
(7.47 to 8.42 fps, +12.7%). The warm-reset repeat took 290 realtics
and the separate Fault060 trial took 291. Checked dispatches across
the first two jobs fell from 59.64 to 52.39 million. The first WP147
job retired 5.43 million direct loads and 3.41 million direct stores.
Counts include startup. This short segment does not establish full-game
speed or long-run stability. All guest probes and five protected writes
passed with no unexpected exits. Peak job temperature was 47.7 °C.

Speed medians in milliseconds across two WP146 and three WP147 jobs
include the WP147 warm-reset repeat. The small slowdowns in four loops
warrant a longer paired comparison before drawing conclusions.

| Speed | Mode 6 | Mode 7 | Time saved (%) |
|---|---:|---:|---:|
| integer | 13.617 | 13.706 | -0.7% |
| branch | 66.369 | 66.516 | -0.2% |
| fp | 43.625 | 44.153 | -1.2% |
| mixed | 51.742 | 18.716 | 63.8% |
| register | 11.090 | 11.193 | -0.9% |

### Next experiment

Evaluate direct JIT accesses through an ARM shadow window with metadata
for each faultable native instruction. WP145 proved selective abort
recovery only on scratch pages. Start with one aligned load and one
store. Prove that a first write can update the guest descriptor and
retry exactly once, while a denied write preserves guest registers,
flags and memory and produces the same frame as checked dispatch.
Compare whole-job exits and timedemo performance. The main potential
saving comes from staying inside translated blocks across accesses.

## WP148 — live ARM shadow pages and fault recovery

Use the paired Wi-Fi lab with the same ROM, MMULib and ADoom inputs.
Run `--profile mmu --compare` for WP147 (7) versus WP148 (8) and a
guest reset, then `--profile mmu --faults` with a fresh output directory.
Mode 8 is a CPU trial. The ordinary 68060 kernel retains mode 7.

### What the CPU comparison measures

The original 040 build clears the translation enable bit when writing
TC (M68k_LINE4.c, MOVEC case 0x003). Its identity JIT can chain blocks
without reconstructing state for guest page faults. The 060 build accepts
that bit and runs the MMULib tests with translation on. WP144's identity
060 diagnostic also used native wide arithmetic. Neither comparison
isolates the cost of a physical 040 versus a physical 060 MMU.

### Execution and recovery

A 512 KiB EL1-only, execute-never window at 450 GiB uses two 4 KiB
leaves per guest data ATC slot. The upper and lower halves of 8 KiB
mappings can fill independently. Fills require a positive ATC match,
a full ordinary system RAM page and a cached ARM translation of the
backing page with the requested permission. A hit checks logical page,
privilege, slot and host generation. The instruction stream still uses
WP146 byte checks. This window serves WP147's aligned, single-memory
MOVE forms. Other operations retain checked dispatch.

The walker revokes both leaves before replacing or flushing a data slot.
Leaf changes use break-before-make and a targeted TLB invalidation.
A generation mismatch prevents reuse after a host mapping change.
Read fills install read-only leaves. A store to one traps before the
guest PC, address registers, flags or data have been changed.

The exception handler accepts only an EL1 data abort on the emulation
core at one of six labelled sites with the armed address and matching
direction. It accepts a final-level translation fault or store permission
fault. The handler skips the faulting instruction and its success marker.
The caller can then retry a store once if a fresh check confirms guest
write permission, the modified bit and ARM write access. Otherwise the
original guest instruction enters checked dispatch for the descriptor
walk, exception frame and retry handling. No arbitrary native instruction
is resumed. This does not recover speculative multi-instruction JIT code.

Monitor subcode 148 appends ARM reads, writes, page fills, initial aborts
and successful store upgrades to the WP147 counters. The guest's five
protected MOVES tests deliberately take the software path. They check
exception delivery separately from actual ARM permission aborts.

### CM5 results

In the first implementation every read-only store trap returned to
checked dispatch. ADoom saw 71,969 ARM aborts across the job. With
the checked upgrade and single retry, the separate fault run saw
4,061. The paired ADoom run below had 4,041 aborts, all successful
upgrades. The separate five Fault060 frames had the expected size
fields (1, 2, 0, 2, 0). Neither boot showed unexpected block exits.
Guest probes passed again after the warm reset.

| ADoom 70 gametics | Realtics | fps | Checked dispatches | ARM reads | ARM writes | Fills | ARM aborts | Upgrades |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| WP147 | 293 | 8.36 | 52,413,233 | 0 | 0 | 0 | 0 | 0 |
| WP148 | 290 | 8.45 | 52,189,852 | 5,621,579 | 3,416,055 | 22,941 | 4,041 | 4,041 |
| WP148 after reset | 290 | 8.45 | 52,308,827 | 5,621,665 | 3,416,017 | 23,080 | 4,032 | 4,032 |
| WP148 separate fault trial | 291 | 8.42 | 52,299,746 | 5,637,213 | 3,415,842 | 23,216 | 4,061 | 4,061 |

Counts bracket the whole job including startup. The 70-gametic segment
improved by three realtics (1.0% throughput), too small a difference
to establish a consistent gain. Speed results are medians of job
medians in ms, two mode 7 samples and three mode 8 samples.

| Speed | Mode 7 | Mode 8 | Time saved |
|---|---:|---:|---:|
| integer | 13.575 | 13.544 | 0.2% |
| branch | 65.581 | 65.846 | -0.4% |
| fp | 43.661 | 43.738 | -0.2% |
| mixed | 19.615 | 19.100 | 2.6% |
| register | 11.180 | 11.158 | 0.2% |

The hardware performed over nine million accesses but the CPU still
made over 52 million checked dispatches. This experiment changes how a
single eligible transfer is made. Reducing dispatch costs further would
require longer generated blocks that span memory accesses, with a native
PC to guest state map for every instruction that can fault.

### Separate identity 060 control

Run `--profile flat --rounds 2` with the same inputs to isolate the
effect of keeping guest translation off from reset. Only this read-only
CPU trial masks TC.E on MOVEC writes. It retains the lower TC bits,
unmodified Kickstart, standard 68060.library and mmu.library, strict FP
and the normal vector 61 integer support package. Unlike WP144 peak it
does not substitute native wide multiply and divide. The runner requires
TC.E clear, zero mapped dispatches and successful guest checks before
and after timing. Do not use this profile to validate guest page protection.
It cannot support software depending on guest address remapping, virtual
memory or write protection. The normal 060 build accepts TC.E writes.

On the Mac the standard mapped-boot validator flagged TC disabled as
expected. The first CM5 boot reported TC $00000210 and passed the vector,
ISP, floating-point and task-switch checks, but returned 20 from
CheckPersist. This probe changes its own code while the instruction
cache is enabled. The identity variant now publishes each patch with
Exec CacheClearU. The mapped variant retains the original binary to
exercise its stricter byte-by-byte revalidation.

With CacheClearU, both CM5 guest probe sets passed. Translation
remained off at the two checks and there were zero mapped dispatches.
Both short ADoom runs took 91 realtics (26.92 fps), versus WP144's
90 realtics (27.22 fps) for the 040 and 290 (8.45 fps) with WP148
translation active. The identity 060 achieved 98.9% of the earlier
040 rate with the original support packages. The difference from
the mapped run includes dispatcher, code generation and revalidation
costs. It cannot be attributed to hardware page lookup alone. The
identity control provides no guest page protection and is unsuitable
as a replacement for the full MMU path.

## WP149 — Hybrid 060 without guest translation

The [hybrid build](68060.md#wp149--68060-hybrid) runs the 060 core with
additional 040-mode FPU operations. The first direct FSIN test stalled.
The revised implementation calls the math helpers from saved CPU context.

On the CM5, `--profile hybrid --rounds 2` passed all eleven guest checks
before and after the timing tests. TheA1200Info reported 68060, integrated
FPU and TC $00000210 with translation off. There were zero guest MMU
dispatches. Short ADoom samples took 91 and 90 realtics for 70 gametics
(26.92 and 27.22 fps). Peak sampled temperature was 43.3 °C with the IO
Board fan. These short runs do not establish sustained performance or
exhaustive instruction compatibility.

## WP151 — Hybrid per-register precision checks

The Hybrid JIT previously replayed every arithmetic instruction in software
if any FP register held a value requiring the extended representation.
Now each instruction checks its source and destination. This includes
write-only square-root destinations, since a fast write would otherwise
leave a stale extended value. Adjacent instructions reuse the checks
already made on the same path. Speculative groups check the union of
additional live inputs and destinations, then replay from the second
operation on a miss. The first result has already committed at that point.

CheckHybrid exercises a late extended input, an extended accumulator and
an overwritten extended destination. The Hybrid version of CheckVectors
places a divide by zero after three additions with FP7 extended. It checks
the committed sum, deferred exception, saved instruction address, status,
FSAVE frame and restart at the waiting instruction.

With the usual private inputs and paired CM5, use separate output directories.

```sh
python3 -B tools/lab/cpu_check.py --host "$CM5" --country GB \
  --profile hybrid --rounds 2 --fp-registers --output work/hybrid-registers
python3 -B tools/lab/cpu_check.py --host "$CM5" --country GB \
  --profile hybrid --rounds 3 --output work/hybrid-speed
```

The register run replaces the usual Speed and ADoom pair with five timed
loops. Each computes and verifies 100,000 additions. The payload first
clears FP2–FP7, then puts 2 + 2⁻⁶² into FP7, then clears FP2–FP7 again.
Only FP0 and FP1 participate in the sums. The 16-operation groups perform
6,250 iterations. The FP7 controls isolate the cost of an unrelated
extended value. Comparing different group lengths also includes changes
in branch overhead.

CM5 medians in milliseconds for 100,000 exact additions (six samples per
condition, 54 MHz ARM counter). The baseline was the WP150 diagnostic on
a45154b. The new in-tree probe includes stack cleanup on a failed sum.

| FP7 state | Adds per iteration | Before | WP151 |
|---|---:|---:|---:|
| Zero at entry | 1 | 1.3195 | 1.3605 |
| Extended | 1 | 34.2100 | 1.3183 |
| Extended | 16 | 35.4090 | 0.1755 |
| Cleared again | 1 | 1.3145 | 1.3208 |
| Cleared again | 16 | 0.1749 | 0.1743 |

All six extended-FP7 runs stayed below 1.34 ms isolated and 0.25 ms
grouped. The ordinary Speed isolated FP median changed from 1.3043 to
1.3196 ms (+1.2%, nine samples). The short ADoom runs took 91, 91, 91
realtics versus 91, 91, 90 previously (26.92 versus 27.02 fps pooled).
These runs show no measurable game speedup. The large gain applies when
an unrelated register would previously have forced software arithmetic.

## WP152–157 — Hybrid arithmetic across integer instructions

### Cost profile (WP152)

On Apple silicon, build the short instruction probe with
`clang -O2 scripts/m68060/fp-cost.c -o /tmp/fp-cost && /tmp/fp-cost`.
The medians over 11 runs of one million iterations were 0.52 ns with
operand guards and an addition, 2.72 ns including a host FPSR clear,
3.65 ns with a read and check alone, and 6.39 ns with both. The range
check and status update together left the median at 6.39 ns. These are
overlapping pipeline costs in representative ARM sequences. They do
not measure guest execution or the full cost of taking an exception.

### Guarded execution (WP153–156)

The Hybrid translator groups 4, 8 or 16 repetitions of the same register
FADD, FSUB, FMUL or FDIV alternating with ADDQ.L or SUBQ.L by one on the
same data register. It also recognises the SUBQ.L / BNE.S loop back to
the FP instruction. The trace uses only opcodes already fetched by the
ordinary translator. It does not extend its unroll limit, move an interrupt
poll, read ahead or cross a memory operation. A short remaining count
uses the original code.

One runtime guard selects the extended-precision FPCR path. It checks
that the FPU is active and the participating operands have exact binary64
mirrors. The group computes in a scratch register, deferring the integer
updates, FPSR and FPIAR. It checks cumulative ARM flags and the final
exponent. Repeated addition and subtraction also check for a sign change
that could conceal cancellation. On failure the scalar path starts at the
first original operation with unchanged guest state. This preserves the
precise PC, rounding, exception enables and original register values.
On success the last integer instruction sets the architectural condition
codes. Other FPCR precisions and unsupported instruction sequences retain
the scalar or existing contiguous path. A single unrelated FP operation
still pays the ordinary precision checks.

### Regression coverage (WP157)

`bash scripts/test-m68060.sh` compares scalar and grouped ARM code on
Apple silicon. The Hybrid suite checks 16,384 register traces, including
an intermediate zero that originally escaped scalar replay, and forces
the first binary64 precision loss at each position in a 16-operation
group. Alternating seven timing pairs gave 2.105 ns per FADD/ADDQ pair
grouped and 8.193 ns scalar on this Mac.

The Hybrid guest probes exercise counts 1–33, integer flags, a sum crossing
the 53-bit boundary, and an enabled inexact exception on the fourth
multiply of a counted loop. They check the deferred exception frame, fault
address, status and counter. Run the two CM5 commands from WP151 in fresh
output directories. Mac-hosted AmigaDOS checks the guest results. The
CM5 exercises the real backward-branch translator.

### CM5 measurements

Median milliseconds from nine samples per loop. WP157 ran on the CM5
over Wi-Fi with read-only storage and the IO Board fan. The 68040 and
WP151 columns are prior runs on the same board, using the same guest
Speed workloads and 54 MHz counter.

| Workload | 68040 (WP150) | Hybrid WP151 | Hybrid WP157 |
|---|---:|---:|---:|
| Integer and rotates | 0.4944 | 0.4966 | 0.4958 |
| Alternating branches | 3.7630 | 2.7452 | 2.7488 |
| 100,000 FADD/SUBQ/BNE iterations | 0.2283 | 1.3196 | 0.1948 |
| Mixed arithmetic and RAM | 0.4122 | 0.3986 | 0.4003 |
| Register additions | 0.3401 | 0.3402 | 0.3401 |

The counted FP workload ran 6.77 times as fast as WP151. This measures
the complete loop, including fewer integer increments or decrements and
branches. It does not establish equivalent performance for arbitrary
isolated FP operations. Short ADoom took 91, 90 and 91 realtics for 70
gametics each (27.02 fps pooled). One realtic separates this from WP151
across the three runs. There is no clear game speedup.

With an unrelated extended value in FP7, six samples gave 0.1950 ms for
the counted loop and 0.1747 ms for groups of sixteen. After clearing FP7
the same loops took 0.1976 and 0.1749 ms. Both sets of guest probes
passed before and after the runs.

## Hybrid mixed FPU runs on the CM5

RetroBench32 1.18 measures two very different instruction streams. Its
MFLOPS loop repeatedly adds zero and multiplies by one. The 320 × 200
Mandelbrot zoom uses FMOVE, FSGLMUL, extended additions and subtractions,
an immediate comparison and conditional branches. The exact binary64 JIT
path cannot cover this mixture. Repeated exits to the single-instruction
dispatcher used to save and restore the entire register context even for
successive register operations.

On a Hybrid precision exit, share the saved context across at most eight
instructions within 32 bytes of a single verified Fast RAM page. Stop at
branches, memory operands, unsupported instructions and partial immediates.
Keep tracing, deferred interrupts, outstanding restarts, enabled traps and
pending FP exceptions on the normal path. Each completed instruction writes
the guest PC, FPIAR, condition codes, accrued flags and full register value.
A vector leaves the faulting instruction for the original dispatcher.
There is no guest loop recognition or change to benchmark timing.

For finite normal FSGLMUL inputs and nearest rounding, multiply the leading
24 bits of each significand into a 48-bit product. Use the existing ties-to-even
rounder and retain the extended exponent. Directed rounding, exceptional
inputs and edge exponents use the general arithmetic routines.

Run `bash scripts/test-m68060.sh` on Apple silicon. The Hybrid suite compares
4,096 mixed instruction prefixes and 65,536 products against transactional
execution, including truncated immediates, extended register shadows, ties,
signed zeros and range exceptions. It checks the eight-instruction bound and
exits for unsupported operands, tracing and FPU state.

### Translated comparisons and branches

In Hybrid mode a mixed run hands control back at FCMP so the translator
can keep register comparisons and comparisons against a normal single
immediate together with the next FBcc. The emitted AArch64 FCMP requires
an active FPU, exact binary64 register copies and normal or zero register
operands. On a miss, execution restarts at the comparison. The helper can
still execute FCMP as its first instruction, including when an extended
register would compare differently from its rounded binary64 copy.

The fast path writes architectural FPSR and FPIAR even when a branch can
use host flags directly. Negative equal operands set both N and Z. The
branch can use live NZCV only with adjacent guest and host instruction
streams. An intervening integer flag change forces the FPSR path. No NaN
passes the comparison guard, so only that adjacent branch can skip the
signalling unordered check. For normal results representable exactly in
binary64, the register writer also constructs the mirror directly without
rounding and converting it back to extended format.

The Mac harness checks 4,096 register comparisons against the arithmetic
model, with and without an intervening ADDQ. It also
checks the emitted B.GT, the single immediate form, both branch directions,
sticky flags, signed zero and exits for inactive, extended and exceptional
operands.

### Hardware comparison

Use [RetroBench32](https://github.com/Retro32UK/RetroBench32) with the
unchanged v1.18 ADF (SHA-256
`0d4c8fdb85b57d640978e9d34eaf5032a204e292774c04814dfb756862d6a822`).
The lab used a private, write-protected DF0 image in the signed Wi-Fi trial
slot, with no guest hard disk. Configuration was CM5, 68060 Hybrid, strict
FP, no guest MMU, PAL AGA and Kickstart 3.1.4. Choose Processor and Memory,
then open results page 3. The original baseline came from Run All Tests,
which starts with the same CPU group. Only a full run produces an overall
score. The zoom gets progressively more expensive, and the program checks
its six-second deadline after a complete picture. These are application
results, not fixed-work microbenchmarks.

| CM5 build | FPU Mandelbrot fps | MFLOPS | MIPS |
| --- | ---: | ---: | ---: |
| 900b851 | 0.20 | 311.68 | 2805.57 |
| Shared context only | 0.52 | 311.80 | 2805.41 |
| Shared context and arithmetic changes | 0.66 | 311.70 | 2803.54 |
| Same build, repeat in the same boot | 0.66 | 311.71 | 2803.34 |
| Translated FCMP and direct mirror writes | 0.76 | 311.69 | 2805.86 |
| Direct branch flags and signed zero support | 0.77 | 311.75 | 2805.63 |
| Direct branch flags, repeat in the same boot | 0.77 | 311.80 | 2808.03 |

Both final runs improved the displayed frame rate by 17% over 84e7925.
A sampled zoom frame matched the previous build byte for byte in both
runs. No throttling was reported. The first step also changes register
writes, so these runs cannot isolate the cost of FCMP. The 0.01 fps
difference between the two new builds is too small to draw a conclusion
about the cost of reconstructing the branch condition.

RetroBench32 derives MIPS from Dhrystones per second divided by 958.
Repeated integer loops can reuse translated code. This score tells us
little about the cost of switching between a translated branch and the
software operations on either side. FSGLMUL and operations requiring
extended precision still interrupt translated execution in this loop.

## Hybrid FPU work packages WP158–WP164

These numbers refer to the FPU series. The earlier WP158 and WP159 in
[CM5-Benchmarks.md](CM5-Benchmarks.md) describe application qualification.

### Scope and numerical behaviour

- WP158 adds a Mac replay of two short register sequences from a quadratic
  escape calculation. It counts the first exit by operation and counts
  instructions executed by the generated code and by the bounded fallback.
  The profile adds no counters to production kernels.
- WP159 and WP162 emit ARM floating-point multiply and divide for register
  FSGLMUL and FSGLDIV. Each operand is truncated to 24 significant bits
  before the operation, matching the existing software model. Exponents
  from −60 through +60 keep nonzero results normal in binary32. Widening
  the result back to binary64 is exact. Both rounding modes must be
  nearest. Zero divisors, wider exponents, extended shadows and exceptional
  operands return to the software path. The extended exponent range is
  preserved there. FINT uses nearest-even when selected and FINTRZ uses
  truncation. Other FINT rounding modes use software.
- WP160 and WP161 keep eligible FMOVE.X, FABS, FNEG and FTST in translated
  code. A register overwritten by a committed move can discard its previous
  extended shadow. Only an uninterrupted sequence may reuse earlier
  validity checks. A failed guard restarts at the current instruction.
  Inexact results set INEX2 and accrued INEX. If INEX2 is enabled the
  instruction restarts before changing guest state for exception delivery.
- WP163 handles extended FADD and FSUB in the mixed software fallback.
  For nearby normal operands, align both significands in a 128-bit
  magnitude and use the discarded low bits for one nearest-even rounding
  to 64 significand bits. Severe cancellation, exponent gaps over 63,
  range edges and other precision or rounding modes use the general code.
  This does not enable the Fast FP build or change the strict MMU model.

### WP164 regression

Run `bash scripts/test-m68060.sh` and `bash scripts/test-cm5-perf.sh`
on Apple silicon. The register suite checks 65,536 direct or restart
cases, explicit vector 49 and 50 recovery, and 65,536 extended add/subtract
cases. The replay runs twice, first timed and then compared at sequence
boundaries against single stepping, including extended shadows, FPIAR and
FPSR. The two sequences exclude comparisons, branches, the integer loop
and display. These counts describe the Mac replay only.

| Mac replay | 741c3c3 | Revised Hybrid |
| --- | ---: | ---: |
| Iterations | 24,769 | 24,769 |
| Translated operations | 0 | 301,534 |
| Software operations | 317,727 | 16,193 |
| Exits at FMOVE / FSGLMUL | 24,769 / 24,159 | 4 / 4 |
| Exits at FADD / FSUB | 0 / 0 | 3,651 / 29 |
| Median CPU ns per iteration, five alternating runs | 209.1 | 128.1 |

The old sequences always exited at their first operation. The higher
FADD exit count reflects how much further the JIT now gets. These are
first exits, not a breakdown of CPU time.

The CM5 ran RetroBench32 1.19 from a private read-only trial disk
(SHA-256 `2e98a733b77e7cf39277508554bbc3e108b707caece197facebcc3116d96ae50`).
The board used the Hybrid profile with strict FP, no guest MMU, PAL AGA
and Kickstart 46.143. The first two runs exercised Processor and Memory.
The final build checks register adjacency before flushing a deferred PC
increment so a bookkeeping instruction cannot prevent reuse.

| CM5 trial | Mandelbrot fps | MFLOPS | Overall | 3D |
| --- | ---: | ---: | ---: | ---: |
| 741c3c3, Run All Tests | 0.77 | 311.74 | 29,335 | 83,333 |
| New operations, processor group | 2.72 | 311.71 | — | — |
| Repeat, same boot | 2.73 | 311.68 | — | — |
| Final build, Run All Tests | 2.83 | 311.92 | 29,330 | 83,333 |

The final Mandelbrot figure was 3.68 times the previous displayed rate.
The QR payload and page 3 agreed. The adaptive zoom changes the work per
frame, so use the Mac replay for a fixed-work comparison. Only one full
run used the final build. The overall score uses the separate MFLOPS loop.
The final run peaked at 51.019 °C without throttling.

A separate read-only CM5 AmigaOS trial passed the startup probes, Speed,
tone and ADoom demo3. ADoom reported 2,134 gametics in 1,539 realtics
(48.53 fps), matching the earlier Hybrid result. Speed medians in ms
were 0.4957 integer, 2.7469 branch, 0.1942 FP, 0.4004 mixed and 0.3401
register. The closing controller check reported zero bad exits and zero
mapped dispatches. Recovery was verified after both trials.

### Review follow-up — 20 and 32 arithmetic operations

The Hybrid profile requires strict arithmetic. CMake rejects a combination
with `CM5_FAST_FP`, which omits exception accounting and delivery. The
Mac-only Fast FP comparison uses the separate standard 060 build. There is
no change to the precision policy of either CPU model.

The straight-line speculative emitter now tries 20 and 32 operations in
addition to 4, 8 and 16. This lets a sequence of five pairs of independent
adds and multiplies on four destinations share the second-through-twentieth
operation checks. The first operation still commits separately. The same
scratch registers, exact-result guards and replay from operation two apply.
The native tests check the first inexact result at every position, including
the two new lengths, and run a register timing probe with additions of zero
and multiplications by one.

| Mac build | 20 instructions, ns/op | 32 instructions, ns/op |
| --- | ---: | ---: |
| Hybrid, previous 16-op limit | 1.888 | 1.195 |
| Hybrid, extended groups | 1.487 | 1.012 |
| Standard 060 with Fast FP | 0.626 | 0.397 |

These are medians of nine interleaved runs of the Apple silicon native
harness. Each invocation measures seven samples and includes the Darwin
wrapper. The loop excludes the Amiga counter and branch. Fast FP changes
more than exception tracking, so the gap cannot be attributed entirely to
flags or converted directly to CM5 MFLOPS.

A separate 20-million-input FSGLMUL test compared the generated path
with `m060_calculate`. All 10,035,007 accepted cases matched including
flags. A double multiply of truncated operands followed by one conversion
to single accepted 11,195,433 cases using a result exponent guard, all
matching. The shipped path retains the conservative input guards. At
sampled zoom depths 0, 20 and 60 respectively, 99.993%, 99.970% and
99.997% of completed iterations fit binary64 exactly throughout. Fit alone
does not guarantee a JIT hit.

Two CM5 processor runs with the longer groups measured 464.81 and
464.99 MFLOPS, both at 2.82 fps in Mandelbrot. RetroBench32 1.19
Run All Tests then measured 465.10 MFLOPS (+49.1% over 311.92),
2.82 fps (3.66 times the 741c3c3 baseline), 2,807.80 MIPS, 30,235
overall and 83,333 in 3D. The full run peaked at 52.118 °C with no
throttling. Longer groups primarily help the register arithmetic loop.
The follow-up AmigaOS trial passed the startup probes, Speed, tone and
closing checks. ADoom demo3 repeated 48.53 fps (1,539 realtics).
Both Wi-Fi trials returned to the recovery kernel.

### Strict FP throughput on independent arithmetic streams

The RetroBench32 1.19 MFLOPS test runs a 20-op register loop with
four independent destinations. It repeatedly adds zero and multiplies
by one. This exercises exact arithmetic, loop control and exception
accounting. It does not measure the cost of general extended operands.
The reported CM4 PiStorm score of 2,078 was supplied as a reference.
We did not reproduce its emulator version, CPU mode or FP policy.

In c7dfdd8, even a successful group read ARM FPSR twice, committed
the first operation separately and checked each remaining input for
nonfinite values. The revised JIT speculates from the first operation
for groups of 8, 16, 20 or 32 register additions, subtractions and
multiplications with at least two destinations. It requires extended
precision mode, an active FPU and no extended shadows on participating registers.
A nonfinite operand must propagate to a final destination or trigger
an ARM exception because every operation reads its destination.
Division and square root do not meet this condition.

All results stay in scratch registers until a single FPSR read is clean
and all destination exponents are normal. Otherwise the JIT clears host
flags and replays scalar instructions from the original PC. An unrelated
extended shadow in Hybrid leaves the fast path available. Short and single-destination
chains retain the early first-op check to avoid expensive early replay.
No loop counts, register numbers or operand identities are special-cased.

Tracing the clean path in the Mac harness's generated mix20 assembly
through return gives 106 AArch64 instructions before and 72 after,
including all 20 FP operations. The count excludes the caller and guest
loop control. Nine interleaved Mac runs gave these median ns/op:

| Mac native harness | 20 ops | 32 ops |
| --- | ---: | ---: |
| c7dfdd8 strict Hybrid | 1.629 | 1.113 |
| Revised strict Hybrid | 1.546 | 1.044 |
| Standard 060 Fast FP control | 0.691 | 0.444 |

The control has different exception semantics. Only strict Hybrid
ran on the CM5. Both strict CPU profiles passed 8,192 new mixed
comparisons each against scalar translation. The tests also cover
overwritten cancellation and switching back to first-op checks when a
later division enters the group.

A rejected variant checked the entire shadow mask. That reduced the
clean path to 65 instructions but produced 677.95 then 113.32 MFLOPS.
The Mac test with an unused FP7 shadow specifically guards against
this fallback. The hardware run did not record the register mask.

| CM5 RetroBench32 1.19 | MFLOPS | Mandelbrot fps |
| --- | ---: | ---: |
| c7dfdd8 processor runs | 464.81, 464.99 | 2.82, 2.82 |
| c7dfdd8 full run | 465.10 | 2.82 |
| Revised processor runs | 592.68, 592.99 | 2.82, 2.82 |
| Revised processor run after reboot | 592.40 | 2.82 |

The revised median is 27.4% above the earlier full run. The reported
PiStorm number is still 3.51 times higher. The exact path still pays for
a host FPSR clear and read, precision and shadow checks, four exponent
checks, four register copies and guest status updates per group. The
instruction count alone cannot attribute the remaining time to these
costs or explain which policies the other emulator uses.

An earlier prototype also speculated over the first operation of
single-destination chains. It reached 675.47 and 675.53 MFLOPS but
increased Mac first-op replay from about 25 to 46 ns and measured
2.79 fps in Mandelbrot. The selected build measured 24.28 ns on that
replay probe. A Wi-Fi capture interrupted by Mac sleep was excluded.

A separate read-only Wi-Fi trial passed Speed, tone and ADoom demo3
(48.56 fps, 1,538 realtics). The first closing media capture was
interrupted by host sleep. The repeat passed all 11 AmigaOS probes
before and after ADoom, with zero mapped dispatches and invalid exits
at shutdown. The controller confirmed return to recovery.

### Counted FP loops on 68060 Hybrid

The JIT can share one host FPSR clear and read across up to eight
iterations of a counted register loop. The body must already qualify
for whole-group speculation (8, 16, 20 or 32 FADD, FSUB or FMUL
operations with multiple destinations). The tail is SUBQ.L #1,Dn
followed by BNE to the first FP instruction. The ordinary branch
translator resolves the target. The next translated PC must match,
so the optimisation works with both short and word displacements.

Only consecutive copies already emitted in this translation are
combined. No extra iterations run between interrupt or throttle checks.
The counter must cover every pass. If a guard fails or the host reports
an exception, the original one-pass path runs with the original counter,
PC and FP registers. Its scalar replay still identifies the faulting
instruction. On success the final SUBQ and BNE execute normally to
produce integer flags and handle the loop exit. This leaves the full
MMU profile and Fast FP unchanged.

The Apple silicon harness translates SUBQ and BNE with the production
emitters. It compares four passes with the same code without fusion.
All 8,192 comparisons matched (2,410 completions and 5,782 exits).
Separate cases exercise overwritten cancellation, an exact extended
result of 2^53 + 1, and an enabled INEX2 on the fourth iteration of a
sum with a shrinking addend. The guest counter is one at the fault.
Across nine runs the median time per FP operation went from 0.676 to
0.577 ns for the 20-operation body, including harness overhead.

The first CM5 prototype assumed BNE.S and measured 592.11 MFLOPS.
A temporary hardware trace showed SUBQ.L #1,D0 followed by opcode
0x6600 (BNE.W). The trace was removed before the following measurements.

| RetroBench32 1.19 processor and memory | MFLOPS | Mandelbrot fps | MIPS |
| --- | ---: | ---: | ---: |
| 20f72e8 median (three runs) | 592.68 | 2.82 | — |
| Counted loops | 1,401.61 | 2.82 | 2,809.88 |
| Repeat, same boot | 1,401.21 | 2.82 | 2,811.96 |

Both rates are from the results screen. The QR code truncates these
four-digit MFLOPS values. The mean of 1,401.41 is 2.36 times the prior
median, about 67% of the reported 2,078 CM4 PiStorm reference. These
runs peaked at 50.469 °C without throttling. The benchmark executes
identity operations on independent registers. Do not extrapolate this
gain to workloads with inexact or extended inputs.

Tracing the four-copy Mac block with a counter greater than four and
all guards passing gives 80 arithmetic instructions in either case.
Total executed ARM instructions through return fall from 307 to 146,
and the number of FPSR clears and reads falls from four pairs to one.

A separate Wi-Fi application trial passed all 11 AmigaOS probes
before and after ADoom demo3 (48.53 fps, 1,539 realtics). Speed and
tone passed, with a median FP time of 0.1942 ms. Closing counters
showed zero mapped dispatches and invalid exits. Both trials returned
to the recovery kernel.

### Reusing exact results across counted loop iterations

A translation that begins and ends at the same counted arithmetic loop
can now branch directly to the next batch of ARM arithmetic. The
translator ends a preceding block at the loop head and budgets space for
whole passes. The first guard keeps the extended-register mask available
for the remaining inputs. One conditional comparison chain checks the
host FPSR and all destination exponents before committing any results.

The direct branch requires another complete batch, a positive signed
counter and no interrupt or throttle request. It accounts for the guest
instructions and updates the counter, PC, flags and FPIAR. A failed
check replays through the existing precise paths. Extended operands,
non-normal results and raised exceptions retain their original handling.
No relaxed FP mode is required.

Mac validation with `scripts/test-m68060.sh` and
`scripts/test-cm5-perf.sh` included 4,096 direct-loop comparisons
(2,395 exits), 8,192 counted-loop comparisons and 2,359,296 MPFR cases.
A changing-input test checks all four accumulators after 128 passes.
An enabled inexact exception at the start of pass five checks the saved
state from pass four and the faulting instruction address.

For a four-pass Mac harness block with interrupt polling and instruction
accounting, the steady path falls from 150 to 126 ARM instructions.
Both paths execute 80 arithmetic instructions and read FPSR once.
The direct path reuses the clean host FPSR. Across nine Mac timings of
256 passes the median was 0.207 ns/op with the normal epilogue and
0.205 ns/op with the direct branch. This isolates the branch change.
The board comparison also includes translation boundary changes.

| CM5 Hybrid, RetroBench32 1.19 | MFLOPS | Mandelbrot fps | MIPS |
| --- | ---: | ---: | ---: |
| 935e429 mean | 1,401.41 | 2.82 | 2,810.92 |
| First Wi-Fi trial | 2,925.40 | 2.83 | 2,807.44 |
| Second boot | 2,926.03 | 2.83 | 2,810.32 |
| Repeat on second boot | 2,924.94 | 2.83 | 2,808.00 |

The three screen readings average 2,925.46 MFLOPS, 2.09× the previous
mean and 41% above the externally reported CM4 PiStorm score of 2,078.
The CM4 was not retested. Peak sampled temperature was 50.469 °C
with no throttling. Two discarded intermediate builds scored 944.92
(paired NEON) and 688.19 (scalar with partial loop translations).
The gain is specific to independent, exact register arithmetic.
Mandelbrot and integer throughput changed very little.

A separate application trial passed all 11 guest probes before and
after ADoom demo3 (48.56 fps, 1,538 realtics, previously 48.53 fps).
Speed and tone passed. The closing monitor reported zero bad exits
and zero mapped dispatches. All Wi-Fi trials returned to recovery.

### Mixed arithmetic and signed zero on strict Hybrid

The mixed Mac replay on a870155 most often stopped on an addition.
A clean zero sum or difference after a mixed register prefix now stays
translated when both guest and host use round-to-nearest. The zero
path checks the entire magnitude, commits the sign and Z flag, and
records the arithmetic PC. Other rounding modes, nonzero subnormals,
extended shadows on inputs and host exceptions retain precise replay.

For guarded FSGLMUL, two truncated 24-bit significands produce at most
48 significant bits. The existing exponent guards keep the product in
normal single range or at zero. The JIT multiplies exactly in binary64,
rounds once to binary32 and compares the widened value with the product
to detect INEX2. This avoids a host FPSR clear/read pair. Enabled
inexact traps still exit before committing. FSGLDIV keeps its own path.

| Fixed Mac replay, 24,769 iterations | a870155 | Revised |
| --- | ---: | ---: |
| Translated operations | 301,534 | 317,022 |
| Software operations | 16,193 | 705 |
| First exits MOVE / SGLMUL / ADD / SUB | 4 / 4 / 3,651 / 29 | 4 / 4 / 231 / 0 |
| Median CPU ns/iteration, seven alternating runs | 154.5 | 114.3 |

All 317,727 operations matched single stepping at sequence boundaries.
The replay excludes display and loop control. The Mac CPU and CM5
performance suites passed, including the MPFR rounding suite, enabled
INEX2 recovery and 48 new signed-zero and cancellation cases.

| CM5 RetroBench32 1.19 Processor and Memory | Mandelbrot fps | MFLOPS | MIPS |
| --- | ---: | ---: | ---: |
| a870155 mean | 2.83 | 2,925.46 | 2,808.59 |
| Revised Hybrid | 3.65 | 2,926.36 | 2,809.31 |
| Repeat on same boot | 3.65 | 2,926.78 | 2,807.84 |

Both Wi-Fi trial readings on page 3 agree with their QR data. The
displayed Mandelbrot rate improved 29%. The zoom is adaptive, so
the fixed replay above is a separate measure of arithmetic cost.
The peak sample was 50.469 °C without throttling.

The separate Wi-Fi application trial passed speed and tone and all
11 guest probes before and after ADoom demo3 (48.53 fps, 1,539 realtics).
Closing counters showed zero faults and bad exits. Recovery was
verified after both the benchmark and application trials.

### Reusing operands and deferring FMOVE flags in mixed Hybrid code

The translator reuses the source bits for FMOVE and FTST and tests
single shadow bits directly. FSGLMUL needs only one range check and
truncation when its operands are the same register or the two copies
of an immediately preceding move. A successful rounding-mode check
also covers subsequent single operations within the same uninterrupted
register sequence. Extended shadows still require precise replay.

When the next multiply or dependent add/subtract will overwrite the
move's status, the fast path commits the move and skips its condition
codes and FPIAR update. The restart path reconstructs both from the
committed destination and the preceding PC before returning to the
dispatcher. An explicit PC advance ends the reuse window.

Tracing the generated Mac blocks for nonzero normal operands, exact
products, successful guards and no extended shadows gives the following
instruction counts. The counts include the block return and exclude
the caller, comparison, integer loop and graphics.

| Mac replay block | ARM instructions before / after | Register transfers before / after |
| --- | ---: | ---: |
| Squares | 187 / 132 | 36 / 23 |
| Update | 185 / 163 | 33 / 27 |

Transfers count FMOV and moves to or from SIMD lanes. The number of
guest operations is unchanged. The 24,769-iteration replay still
executes 317,022 translated operations and 705 in software. All
317,727 matched single stepping at sequence boundaries.

The new tests compare six sequences against eager move flags across
12,288 inputs, including 6,904 restarts after the initial move. They
cover swapped operands, shadows, nonfinite values, signed zero,
rounding modes, enabled inexact traps and successive squares. A separate
test checks explicit PC advancement. Both Mac regression scripts passed.

Seven alternating Mac runs in isolation gave 108.0 ns/iteration for
both builds. A separate set during regression testing gave 116.0 and
114.9 ns. The smaller instruction count did not yield a repeatable
Mac timing gain.

The CM5 application trial passed speed, tone and all 11 guest probes
before and after ADoom demo3 (48.56 fps, 1,538 realtics). Closing
counters reported zero faults and bad exits. Recovery was verified.

| CM5 RetroBench32 1.19 Processor and Memory | Mandelbrot fps | MFLOPS | MIPS |
| --- | ---: | ---: | ---: |
| 0d092dd mean | 3.65 | 2,926.57 | 2,808.58 |
| Revised Hybrid | 3.91 | 2,926.49 | 2,807.92 |
| Repeat on same boot | 3.91 | 2,927.53 | 2,808.35 |
| Final build with explicit PC guard, new boot | 3.90 | 2,927.00 | 2,809.35 |

The final page 3 and QR readings agree, up 6.8% from the previous
Mandelbrot rate. This adaptive zoom score measures a different workload
from the fixed Mac replay. Peak sampled temperature across the benchmark
boots was 49.920 °C with no throttling. Both returned to recovery.

### WP170–173 — mixed Hybrid expressions

WP173 introduced relaxed FP64 as an opt-in policy. From WP174,
`CM5_060_HYBRID=ON` selects it by default on CM5 and the Mac host.
Set `CM5_RELAXED_FP64=OFF` for strict Hybrid behaviour. The build script
resets the CMake option on every build. Leave `CM5_STRICT_FP=ON` and
`CM5_FAST_FP=OFF` in both cases.

* **WP170** checks sums and differences with an error-free TwoSum
  residual. A nonzero residual sends the whole expression back to the
  original scalar translation before any guest write. This removes
  host FPSR polling from the successful path.
* **WP171** retains accrued inexact from the truncated products and
  writes condition codes and FPIAR once at the final exact add or
  subtract. No intervening instruction can observe partial flags.
  Enabled guest exceptions bypass this path.
* **WP172** groups four to eight adjacent FMOVE, FSGLMUL, FADD and
  FSUB register instructions, with at most three destinations. Scratch
  registers hold all results until commit. The JIT checks the active
  FPU, extended shadows, precision, rounding and input range before
  speculation. Nonzero inputs must have unbiased exponents from −60 to
  +60. Only inputs or copies of inputs may feed a multiply. This keeps
  products, sums and residuals within the safe normal range or at zero.
  The strict path retains Motorola operand truncation and rounds the
  48-bit product once to single precision.
* **WP173** uses ordinary binary64 multiplication and
  addition/subtraction inside eligible expressions. It skips Motorola
  operand truncation, extended residual checks and new accrued inexact
  flags there. FSGLMUL still rounds the product to binary32 before
  widening it back to binary64. It still commits the final N/Z and FPIAR
  and preserves earlier accrued flags. It can change the numerical
  result and escape count. It is a throughput experiment. Other
  instructions and failed guards use the original implementation.

The native harness compares strict results against single stepping and
the experimental results against separately rounded binary64 operations
within the guard, falling back to the strict reference elsewhere. Run
`bash scripts/test-m68060.sh` and `bash scripts/test-cm5-perf.sh`.
Both policies matched the unfused implementation in 8,192 guard cases
including 2,423 later restarts. A separate 8,192-case exponent sweep
matched 1,413 complete strict traces and 6,779 precise prefixes. All
8,192 relaxed traces matched their binary64 reference.

| Mac mixed replay | 19bf76e | Strict | Relaxed FP64 |
| --- | ---: | ---: | ---: |
| Median CPU ns per iteration, seven alternating runs | 109.8 | 73.6 | 63.7 |
| Iterations | 24,769 | 24,769 | 24,771 |
| Translated operations | 317,022 | 317,595 | 317,715 |
| Software operations | 705 | 132 | 38 |

The relaxed replay took two additional iterations on the same inputs.
Its reference agreement does not establish 68060 equivalence.

The first experimental version kept full binary64 products. It took
64.4 ns/iteration on the Mac in an earlier timing set but ran slowly on
the CM5. A Mac diagnostic cleared expression tracking after the fifth
instruction of the update block. This left its final move and subtract
on the scalar path. Software operations rose from 326 to 77,145 with
full-width products. Keeping single result rounding reduced them to 38
on the same split workload. This reproduces a performance hazard, though
the CM5 measurements do not directly record where blocks were split.

The CM5 used RetroBench32 1.19, Processor and Memory, over Wi-Fi with
the same read-only ADF in each trial. Zoom depth changes with speed,
so these rates include different amounts of work per frame.

| CM5 Hybrid | Mandelbrot fps | MFLOPS | MIPS |
| --- | ---: | ---: | ---: |
| 19bf76e final | 3.90 | 2,927.00 | 2,809.35 |
| Strict | 7.20 | 2,925.82 | 2,810.59 |
| Strict repeat | 7.20 | 2,927.49 | 2,808.59 |
| Rejected full-width product | 3.19 | 2,925.15 | 2,809.24 |
| Full-width repeat | 3.19 | 2,928.04 | 2,810.79 |
| Final relaxed FP64 with single product rounding | 8.78 | 2,925.65 | 2,807.80 |

Strict improved by 84.6% over the previous final build. The single
final relaxed run was 21.9% faster than strict. The score and screenshot
agree with the QR Mandelbrot field. Strict remains the recommended mode
for compatibility. The strict application trial passed speed, tone and
all 11 guest probes before and after ADoom demo3 (48.56 fps, 1,538
realtics), with zero closing faults or bad exits. The application trial
was only run in strict mode. No benchmark trial reported throttling.
Recovery was verified after each Wi-Fi trial.

### WP174 — Hybrid default and Mandelbrot comparisons

Relaxed FP64 is now the Hybrid default. Use
`CM5_060_HYBRID=ON CM5_RELAXED_FP64=OFF` for strict arithmetic.
The 040 and MMU-enabled 060 profiles are unchanged.

Once the relaxed expression has passed all entry checks it writes
directly to the mapped FP registers. There are no later replay points.
An adjacent FCMP.S against a positive normal constant can reuse the
final sum or difference. The translator skips the status update that
the compare would immediately overwrite and takes N and Z from ARM
condition codes. Other comparisons keep the general checks.

RetroBench32 1.19 Processor and Memory ran twice per trial on CM5 over
Wi-Fi. Each pair used one boot. Neither trial reported throttling.

| Hybrid build | Mandelbrot fps | MFLOPS | MIPS |
| --- | ---: | ---: | ---: |
| WP173 relaxed baseline | 8.78 | 2,925.65 | 2,807.80 |
| Direct writes and compare reuse | 9.43 | 2,926.36 | 2,810.96 |
| Repeat | 9.43 | 2,927.62 | 2,810.08 |
| Also shorten range checks and forward moves | 8.93 | 2,926.36 | 2,809.29 |
| Repeat | 8.93 | 2,927.30 | 2,811.00 |

The selected build gained 7.4% over WP173 relaxed. The additional
changes cost 5.3% on CM5 and were discarded. Seven alternating Mac
arithmetic replays gave medians of 67.3, 65.3 and 65.2 ns/iteration
respectively. That replay omits the compare and branch.

The Mac harness now accounts for deferred PC advances on taken branches.
Both arithmetic modes passed 4,096 new checks of the sum of squares,
comparison, status, FPIAR and branch destination, including scalar replay.
The CPU, performance and machine profile suites passed.

The selected relaxed build passed speed, tone and all 11 CM5 guest
checks before and after ADoom demo3 (48.53 fps, 1,539 realtics).
Closing counters showed zero faults and zero bad exits. Recovery was
verified after the Wi-Fi trials.

### WP175 — complete mixed floating-point loops

Use `CM5_060_HYBRID=ON CM5_FP_LOOP_JOIN=ON` for the experimental
implementation on CM5 or the Mac host. It requires relaxed FP64.
At WP175 the join was opt-in. See WP179 for current defaults.

The JIT can now connect two eligible register expressions through a
positive immediate FCMP.S and forward FBGT. On fall-through, the second
expression reuses the first expression's unchanged input bounds and
shadow checks. It checks newly introduced inputs and recomputed values.
An escape or failed check resumes at the original comparison, before
any update writes. The normal loop branch handles the integer counter.
At a resolved loop head the translator budgets another whole pass,
including detached exits, before unrolling. The regular loop epilogue
still polls interrupts and throttling. Partial translations and scalar
restarts are still possible.

The Mac harness now translates the two groups, comparison, both branches
and integer counter together. Strict, relaxed and joined builds passed
192 cases each covering escape, iteration limit, interrupt and throttle.
The joined build matched the unjoined path in 4,096 differential cases
including 3,142 restarts. Median Mac CPU time over seven runs of a
bounded 48-iteration input fell from 6.69 to 6.16 ns per iteration.
These measurements exclude display, pixel setup and most escape paths.

RetroBench32 1.19 Processor and Memory on CM5 over Wi-Fi, two runs per boot

| Strategy | Mandelbrot fps | Repeat fps |
| --- | ---: | ---: |
| WP174 relaxed reference from the previous session | 9.43 | 9.43 |
| End the prefix at the loop head and emit one pass | 8.98 | 8.98 |
| End the prefix, join expressions and budget unrolling | 8.69 | 8.69 |
| Keep the prefix inline and join expressions (opt-in) | 8.79 | 8.80 |
| Reuse space occupied by superseded expression code | 8.64 | 8.64 |

The opt-in build averaged 6.7% below WP174. The compact variant removed
95 assembly lines in the Mac harness but did not improve CM5 throughput.
No run reported throttling. The benchmark changes zoom depth with speed.
The measurements do not isolate branch prediction, code layout or the
cost of redoing the comparison on escape. Measure those paths on a fixed
set of pixels before changing the default.

The opt-in CM5 application trial passed speed, tone and all 11 guest
checks before and after ADoom demo3 (48.53 fps, 1,539 realtics).
Closing counters recorded zero faults and zero bad exits. Every trial
returned to the recovery kernel over Wi-Fi.

### WP176 — fixed-depth Mandelbrot profile

WP175 joined the two FP expressions successfully in the Mac harness.
On CM5 an unrolled translation could start in pixel setup and run out
of room partway through a later iteration. The next translation could
then begin inside the loop. The Mac runner enters one complete loop
per pixel and never exercises that translation boundary.

The new guard budgets another whole pass at backward branches even
when the translation starts before the loop head. It includes pending
exits and uses the existing interrupt and throttle checks. A separate
relaxed Hybrid change translates FMOVE.L and FMOVE.S from data registers
when the FPU is active and control modes are at their defaults. Signed
32-bit integers, normal binary32 values and signed zeros fit exactly
in binary64. Exceptional inputs and other modes retain the original
dispatcher. This also prevents a software move from consuming the first
few register operations of the following expression.

#### Reproduction

On Apple silicon run `bash scripts/test-m68060.sh`. The joined suite
prints Orbit lines for the ordinary and joined versions in ABBA order.
For CM5 use the WP175 private Hybrid corpus, signing setup, fan and
read-only trial slot. In each invocation use a fresh output directory.
The environment switch replaces the Speed job only in this profile.

```sh
for mode in OFF ON; do
  CM5_ORBIT_PROFILE=ON CM5_FP_LOOP_JOIN="$mode" \
    python3 -B tools/lab/run_cm5.py --hybrid --country GB --host "$CM5" \
    --jobs doom --output "orbit-$mode"
done
python3 -B tools/lab/orbit.py orbit-OFF/speed/guest.txt orbit-ON/speed/guest.txt
```

The standalone guest uses the same inner operations and 48-update limit
as the RetroBench32 loop. It excludes drawing and automatic zoom.
X and Y run from −63 through 63 in steps of two, row major. The wide
and close grids use c = (−0.75 + X/s, 0.125 + Y/s) with s = 64 and
2,048 respectively. The bounded control repeats (−0.125, 0.25).
Each completed update contributes one comparison. An escape adds one
final comparison. Each sample checks the update count, number of escapes
and a rolling checksum of the 4,096 pixel counts.

| Grid | Updates | Escapes | Tests | Checksum |
| --- | ---: | ---: | ---: | --- |
| Wide | 89,412 | 2,591 | 92,003 | 3771b7b4 |
| Close | 155,937 | 1,795 | 157,732 | a8bea3fd |
| Bounded | 196,608 | 0 | 196,608 | 00000000 |

One warm-up grid precedes three timed grids per CM5 case. Snapshots
use the ARM virtual timer, cycle counter and PMU events 0x08 (retired
instructions), 0x12 (predicted branches), 0x10 (mispredictions) and
0x01 (L1 instruction-cache refills). Counters 2–5 are dedicated to
this opt-in trial. Differences are modulo 2^32. Dispatcher visits,
explicit JIT fallback requests and translations are distinct counters.
Samples include guest setup per pixel, dispatcher work, timing trap
overhead and any interrupts on the emulation core. Mac CPU times cover
the native harness and its register setup. Compare relative changes
within each platform.

#### Median nanoseconds per escape test

| Implementation | Wide | Close | Bounded |
| --- | ---: | ---: | ---: |
| Mac ordinary | 6.99 | 6.65 | 6.64 |
| Mac joined | 6.52 | 6.10 | 6.09 |
| CM5 WP175 ordinary | 49.24 | 35.46 | 31.74 |
| CM5 WP175 joined | 55.22 | 42.29 | 38.46 |
| CM5 translated integer moves, ordinary | 36.81 | 28.12 | 25.68 |
| CM5 translated integer moves, old join layout | 44.62 | 36.83 | 34.42 |
| CM5 translated integer moves, corrected join layout | 33.98 | 25.06 | 22.54 |

The Mac medians use 28 observations per cell across seven runs. Every
CM5 sample matched the Mac counts and checksum. On the bounded grid
the median counters per grid were as follows.

| CM5 build | Dispatcher visits | Fallback requests | L1I refills | Branch misses | Cycles/test |
| --- | ---: | ---: | ---: | ---: | ---: |
| WP175 ordinary | 20,673 | 8,256 | 6 | 8,485 | 76.16 |
| WP175 joined | 61,633 | 8,256 | 69,657 | 17,129 | 92.30 |
| Integer moves, ordinary | 16,577 | 4,160 | 17 | 4,351 | 61.64 |
| Integer moves, old join layout | 53,441 | 4,160 | 237,002 | 4,824 | 82.62 |
| Integer moves, corrected layout | 16,577 | 4,160 | 21 | 4,402 | 54.09 |

The integer change removed one request per pixel. The remaining 4,160
match one memory load per pixel plus one per row. The layout change
alone reduced bounded time by 34.5% while explicit fallback requests
held steady. This points to translation boundaries and instruction
fetch. The counters cannot assign an exact stall cost to each refill.
Median new translations were zero in every cell after warm-up.

The first five trials used FMOVE.L to clear the two coordinates.
RetroBench32 uses FMOVE.S from a data register, so the final guest
uses that form. Repeating the measurements with the single-precision
move path gave the following medians in ns/test.

| Final setup | Wide | Close | Bounded |
| --- | ---: | ---: | ---: |
| Ordinary | 37.034 | 28.476 | 25.852 |
| Joined | 34.037 | 25.092 | 22.645 |
| Time reduction | 8.1% | 11.9% | 12.4% |

Both builds still had 4,160 explicit requests per grid. Refills changed
with layout even for the ordinary build, which had 24,590 on the
bounded grid with single setup and 17 with integer setup. Time differed
by less than 1%. Neither refill counts nor branch misses alone explain
the result. The fixed replay isolates the orbit loop. It loads axis
coordinates from a table, whereas RetroBench32 computes them per pixel.

All seven CM5 trials passed the initial and closing CPU checks, tone,
and ADoom demo3 (48.53–48.56 fps). There were no closing faults or
bad exits. Each trial returned to recovery.

#### RetroBench32 1.19 with profiling disabled

| CM5 Processor and Memory | Mandelbrot fps | Repeat fps |
| --- | ---: | ---: |
| WP174 reference | 9.43 | 9.43 |
| Integer move change only, ordinary | 9.43 | 9.44 |
| Final ordinary | 9.44 | 9.43 |
| Final joined | 8.69 | 8.69 |

All three WP176 application benchmark boots returned to recovery without
reported throttling. Joining stayed opt-in at WP176. The measured gain applies to
the fixed-grid kernel. RetroBench32 has a different translation prefix,
including FSGLMUL.L and immediate single arithmetic in coordinate setup,
and the zoom varies with throughput. Measure the actual prefix and its
software FP run boundaries before attributing the remaining gap.

### WP177 — complete Mandelbrot pixels and software FP transitions

The optional pixel profile replaces the lab Speed job. It computes Y
once per row and X for every pixel on a 320 × 200 grid. Timing includes
the coordinate multiply and offset, clears, escape comparison, both
branches, up to 48 updates and a byte store per pixel. Scale preparation,
hashing, colour conversion and display are outside the measurement.
Zoom 0 starts at 3.2 / 320. Zoom 20 uses 20 single steps of 0.93.
One warm-up precedes three measured frames at each depth.

Use the same private Hybrid trial setup as WP176, with fresh directories.

```sh
for mode in OFF ON; do
  CM5_PIXEL_PROFILE=ON CM5_FP_MIXED_SOURCE=ON CM5_FP_LOOP_JOIN="$mode" \
    python3 -B tools/lab/run_cm5.py --hybrid --country GB --host "$CM5" \
    --jobs doom --output "pixel-$mode"
done
python3 -B tools/lab/orbit.py pixel-OFF/speed/guest.txt pixel-ON/speed/guest.txt
```

Each successful m060_fp_run counts once. software_ops counts the
instructions it consumes before returning to dispatch. The four entry
classes cover long integer products, immediate operands, registers and
comparisons, with comparisons counted first. Other entries only affect
the totals. A request can also reach another handler. These counters
measure software runs, not the exact number of direct JIT edges.
Interrupts can contribute a few extra calls. Each CSV column uses its
own median. The denominator is updates plus escapes, including the final
comparison of each escaped pixel.

The original setup starts 64,200 runs per frame at FSGLMUL.L. Each row
consumes two software instructions and each pixel consumes four, for
256,400 instructions before incidental activity. Joining the orbit loop
leaves this cost unchanged.

Relaxed Hybrid can now translate FSGLMUL.L from a signed data register
and FADD.S or FSUB.S with a normal immediate. Truncating both product
inputs to 24 significant bits gives an exact binary64 intermediate.
The final single rounding sets current and accrued inexact flags.
Offset calculations commit only if exact. A failed guard resumes at
the same guest instruction with the preceding results intact.

On Apple silicon, `bash scripts/test-m68060.sh` exercises both loops
and both coordinate paths. All 24,576 mixed-source cases passed, with
12,014 commits matching the reference and 12,562 precise exits.
The Mac harness enters a separate generated block to test translated
setup, while the software control calls the helper directly. Seven-run
medians for ordinary loops went from 8.716 to 10.156 ns/test at zoom 0
and 7.318 to 7.883 at zoom 20. Joined medians went from 8.215 to 9.682
and 6.882 to 7.277. This harness adds an entry and omits the actual
dispatcher cost. Use the CM5 trials to evaluate end-to-end performance.

#### CM5 results

Set CM5_FP_MIXED_SOURCE=OFF to reproduce the WP176 baseline with the same instrumentation.
All samples matched the Mac results at zoom 0 (1,003,246 updates,
48,053 escapes, hash 292108b4) and zoom 20 (2,739,500 updates, 10,418
escapes, hash 79eaa72f).

| Setup | Loop | Zoom | ns/test | Cycles/test | Instructions/test | Software runs | Software ops |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Original | Ordinary | 0 | 30.151 | 72.36 | 221.46 | 64,200 | 256,400 |
| Translated | Ordinary | 0 | 20.605 | 49.45 | 154.80 | 3 | 14 |
| Original | Ordinary | 20 | 21.615 | 51.88 | 171.73 | 64,201 | 256,406 |
| Translated | Ordinary | 20 | 18.661 | 44.79 | 148.78 | 88 | 412 |
| Original | Joined | 0 | 27.429 | 65.83 | 196.99 | 64,200 | 256,400 |
| Translated | Joined | 0 | 16.794 | 40.31 | 126.85 | 1 | 6 |
| Original | Joined | 20 | 18.395 | 44.15 | 144.65 | 64,201 | 256,406 |
| Translated | Joined | 20 | 14.407 | 34.58 | 118.01 | 0 | 0 |

The fixed cost matters most at shallow zoom where more pixels escape
early. No measured frame in the new setup entered software at the long
product. Residual runs started at register operations. All four trials
passed the initial and closing Hybrid checks, tone and ADoom (48.53 to
48.56 fps) and returned to recovery.

#### RetroBench32 1.19 with both profiling switches off

| Mixed source | Loop join | Mandelbrot fps | Repeat fps |
| --- | --- | ---: | ---: |
| Off (WP176 default) | Off | 9.44 | 9.43 |
| Off (WP176) | On | 8.69 | 8.69 |
| On | Off | 8.60 | 8.60 |
| On | On | 9.51 | 9.50 |

Both new Wi-Fi application trials returned to recovery without
throttling. The ordinary loop lost about 8.9% in the application despite
the fixed-grid improvement. Enabling both experiments gained about
0.7% over the previous default, too small to establish a reliable win
from two samples. WP177 kept CM5_FP_MIXED_SOURCE and CM5_FP_LOOP_JOIN off
by default. The rebuilt default matched the previous application image
apart from the build ID and timestamp.

The replay isolates the per-pixel work at two depths. It does not
establish which translations dominate the live, variable-zoom workload.
The next useful measurement is a histogram of actual guest entry and
exit PCs with software runs and completed iterations per zoom step.

### WP178 — live RetroBench32 Mandelbrot by zoom

The WP177 fixed grids end at zoom 20. The real Processor and Memory
benchmark advances five zoom steps after **each** frame, for about six
seconds. A faster implementation reaches harder frames. A direct
comparison needs the same scale as well as the overall score.

#### Reproduction

Use a private read-only Hybrid trial with the local RetroBench32 ADF.
The lab recognises the [1.22 disk](https://github.com/Retro32UK/RetroBench32/blob/dae380b35b4c4f38fdf33f9a09bfb041855df47d/RetroBench32-1.22.adf)
and the original 1.19 control by SHA-256. Do not use 1.21, which has a
memory overrun in the 4 MB random test. The default ADF selector still
accepts only State of the Art. No disks or ROMs are distributed here.

Set CM5_RETROBENCH=ON and CM5_LIVE_PROFILE=ON for a profile, or only
CM5_RETROBENCH=ON for score measurements. Example using the paired lab
environment with its existing firmware, ROM and signing configuration

```sh
export CM5_FP_MIXED_SOURCE=ON CM5_FP_LOOP_JOIN=ON CM5_FP64_OFFSETS=ON
export CM5_RETROBENCH=ON CM5_LIVE_PROFILE=ON
PYTHONPATH=tools/lab:benchmarks python3 -B - "$ADF" "$OUT" <<'PY'
from pathlib import Path
from run_cm5 import build
import sys
dest = Path(sys.argv[2])
dest.mkdir(parents=True, exist_ok=False)
image = build('GB', dest, cpu_profile='hybrid', corpus=True, adf=Path(sys.argv[1]))
(dest/'trial.img').write_bytes(image)
PY
```

Use the normal signed one-shot upload and select Processor and Memory.
After the results appear, before returning to recovery, collect the
completed samples using the paired controller. Use one controller at a
time. For an existing session use `live_mandel.capture(c)` and save the
returned bytes instead. Offline decoding needs no controller key.

```sh
python3 -B tools/lab/live_mandel.py run.bin --host "$CM5" --key "$KEY" >run.csv
python3 -B tools/lab/live_mandel.py run.bin >repeat.csv
CM5_LIVE_SWEEP=1 bash scripts/test-m68060.sh
```

The translator locates the column multiply and immediate subtraction
at translation time. No guest patches or added JIT instructions are
needed. On the emulation core the dispatcher samples PC, the row
counter and FP5, bounded to the 320 × 200 calculation. The first frame
can miss its initial row setup while locating the loop. Entry bins count
dispatcher visits, including returns from software. Request bins count
guest PCs asking for a slow exit. Neither includes direct links inside
the JIT. Offsets in bytes are relative to the column FMOVE.

| Offset | Guest operation |
| ---: | --- |
| −24, +4 | Y and X integer products |
| +8 | X immediate subtraction |
| +24 | Clear iteration counter after setup |
| +26, +34 | Start the two square expressions |
| +50 | Compare sum of squares with 4 |
| +62 | Start coordinate update |
| +74, +78 | Add the Y and X coordinates |
| +90 | Increment iteration count |
| +98, +124 | Bounded and escape paths |

The 54 MHz clock measures the first to last observed dispatch per
frame. It excludes most presentation and time between frames. Profiling
itself costs time, especially on dispatch-heavy frames. Publication
uses the next first row or an idle interval after row 199. Collection
is bounded to 320 immutable records as of WP180. The decoder checks FP5 against
the binary32 zoom recurrence, all 200 row transitions, counter sums
and run lengths. A missing or reordered depth fails validation.

#### What changes as the zoom increases

At zoom 225 every pixel completes 48 updates and every coordinate
fits binary64. At zoom 285 the same 3,072,000 updates are needed, but
31,072 pixels have at least one extended coordinate in the Mac replay.
Retaining the lower bits of a coordinate forces repeated register
expression guards to fail. Merely translating the coordinate setup
cannot fix this. In the joined run at 285, the update at +62 requested
1,187,390 slow exits. The two square starts requested 854,704 and
332,686. The immediate subtraction itself accounted for only 24,800.

The optional CM5_FP64_OFFSETS switch requires relaxed Hybrid and
CM5_FP_MIXED_SOURCE. It rounds eligible immediate single additions
and subtractions to binary64. This can lose up to 11 significand bits
compared with extended precision and can change other programs.
It reports current and accrued inexact, leaving enabled traps, other
rounding modes and pre-existing extended inputs on the normal path.
This option also extends the lower bound for those offsets and the
signed integer single product from 2^-60 to 2^-126. Multiplication by
a nonzero integer cannot reduce the magnitude below the normal single
range. The general expression guard is unchanged. All three experiments
were off by default until WP179.

The Mac sweep uses the native JIT harness with the same scales and
guest operations. Extended coordinates run through the software engine.
For zoom 0 through 300 in steps of five, all 61 iteration-count hashes,
escape counts and update totals matched between the two relaxed policies
in both loop modes. A separate Mac reference execution of the actual
guest routine from local memory used the instruction dispatcher. It
differed from **both** relaxed sweeps at 24 depths (0 through 115), by
at most 6 escapes and 29 updates per 64,000 pixels. The relaxed modes
are therefore unsuitable as a strict numerical reference. The reference
program and disk are private. The Mac timings exclude board dispatch
and video costs.

#### Live CM5 profile, RetroBench32 1.19

Each cell gives milliseconds in the observed dispatch window and
successful software FP runs. A dash means the run ended earlier.

| Zoom | WP176 default | Mixed source + joined | Also FP64 offsets | Also wider range |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 34.31 / 64,199 | 19.98 / 0 | 20.06 / 0 | 20.01 / 0 |
| 225 | 64.94 / 64,200 | 43.67 / 0 | 43.70 / 0 | 43.65 / 0 |
| 285 | 757.18 / 2,743,046 | 746.97 / 2,703,678 | 43.67 / 0 | 43.62 / 0 |
| 510 | — | — | 1,700.88 / 6,144,087 | 43.82 / 0 |
| 695 | — | — | — | 43.92 / 0 |

The first two captures publish only on the next row zero and omit the
terminal frame. The final two also flush after inactivity. At zoom 510
FP5 falls to 8.43928e-19, below the former range guard. The integer
products went to software, which also absorbed the immediate offsets.
That reinstated extended shadows despite the new JIT policy.

The revised profile covered 140 consecutive frames with zero software
runs in the window. At zoom 285 the dispatcher still visited +26 and
+98 exactly 64,000 times each. The next priorities are the translated
48-update loop itself and the transitions at pixel boundaries. The data
do not separate those costs yet. Kicking more operations out of software
cannot materially improve this particular window.

#### Uninstrumented Processor and Memory scores

| Release | Hybrid configuration | Mandelbrot fps | Repeat fps |
| --- | --- | ---: | ---: |
| 1.19 | WP176 default, earlier control | 9.44 | 9.43 |
| 1.19 | WP177 mixed sources and joining, earlier control | 9.51 | 9.50 |
| 1.19 | Add FP64 offsets, original range | 13.85 | 13.86 |
| 1.19 | FP64 offsets and wider range | 23.42 | 23.48 |
| 1.22 | FP64 offsets and wider range | 23.44 | 23.52 |

The final 1.19 mean is 2.49 times the earlier default mean. Profiling
on 1.19 gave 23.22 fps. Both 1.22 runs used the uninstrumented image.
Use 1.22 for future scores. All seven Wi-Fi trials returned to recovery
without reported throttling. The highest sampled temperature was 47.7 °C.

### WP179 — Hybrid defaults and bounded FP loop chaining

WP178 is the default in relaxed 68060 Hybrid on the Mac and CM5.
CM5_FP_MIXED_SOURCE, CM5_FP64_OFFSETS and CM5_FP_LOOP_JOIN inherit
CM5_RELAXED_FP64. The build scripts set these on every run to prevent
a previous CMake configuration overriding the requested policy. With
direct CMake use, choose a fresh build directory or set the options
explicitly. CM5_RELAXED_FP64=OFF retains strict Hybrid. See
[68060 modes](68060.md) for precision implications.

CM5_FP_LINK uses the WP40 link cache. Each
dispatcher entry permits 32 credits. A block exit after a translated
mixed FP expression following a comparison uses one. All other
eligible exits cost four, retaining the usual eight-hop limit for
ordinary code. A miss, exhausted budget, pending interrupt or frame
revalidation request returns control to the dispatcher. The budget
check preserves NZCV. Trace and throttled execution bypass linking.
FP guard failures continue to use the local exit for software replay.
The code has no dependency on benchmark addresses, register numbers
or image contents.

Build relaxed Hybrid with WP179 enabled by default

```sh
PI=5 CM5_060_HYBRID=ON CM5_IO_FAN=ON bash scripts/build-kernel.sh
```

Use the WP178 lab procedure with RetroBench32 1.22 to measure live
frames. Select one of the following combinations before building.

| CM5_FP_LINK | EMU68_CHAIN | Policy |
| --- | --- | --- |
| OFF | OFF | WP178 defaults |
| OFF | ON | Standard eight-hop chaining |
| ON | OFF | Weighted FP chaining (relaxed Hybrid default) |
| ON | ON | Explicit standard chaining takes precedence |

The profile records dispatcher returns. A transfer directly between
translated blocks never reaches the probe. Compare the same FP5
scales. The measurements below use medians over zoom 120 through 650
inclusive in steps of five. Every pixel in those 107 frames completes
48 iterations in the Mac replay. Full scores come from separate
boots with the live profile disabled.

Run `bash scripts/test-cm5-perf.sh` on Apple silicon to check the
generated link code, each remaining budget from 0 through 32, frame
changes, interrupts, trace, throttling and cache collisions. The
ordinary and FP exits run on the same host CPU as the generated blocks.
The hosted MMU suite (`bash scripts/m68060/test-host.sh`) needs the
MMU-enabled model. Its cross-page MOVEC priority check expects a
translation fault that the no-MMU Hybrid cannot generate.

#### RetroBench32 1.22 on BCM2712

| Profiled build | Frames | Dispatches/frame | Dispatches/pixel | ms/frame | Mandelbrot fps |
| --- | ---: | ---: | ---: | ---: | ---: |
| WP178 default | 140 | 128,400 | 2.0063 | 43.6964 | 23.22 |
| Standard eight-hop | 149 | 14,273 | 0.2230 | 41.0513 | 24.80 |
| FP-only prototype | 151 | 4,402 | 0.0688 | 40.4893 | 25.00 |
| WP179 weighted | 151 | 3,931 | 0.0614 | 40.4725 | 25.13 |

The dispatcher count fell 96.94% with the weighted policy. The timed
window shortened by 7.38%. At zoom zero, which has many early exits,
visits fell from 150,745 to 12,695 and the window shrank from 19.94 to
16.48 ms. None of the measured windows requested a software FP exit.
The remaining work includes the translated arithmetic, guard checks
and guest branches. The small improvement moving beyond eight hops
suggests limited scope for another large gain from longer chains.

The FP-only prototype used a 31-hop limit and returned normally at
other exits. It still paid for chain setup and publication while
executing integer code. Dhrystone performance dropped by about 5%.
WP179 retains the ordinary link path and charges the two kinds of
transfer differently. The prototype is recorded here for comparison.

| Unprofiled build | Mandelbrot fps | Dhrystones | MFLOPS |
| --- | --- | --- | --- |
| WP178, previous 1.22 run | 23.44 / 23.52 | 2,683,695 / 2,683,848 | 2,924 / 2,925 |
| FP-only prototype | 25.08 / 25.04 | 2,551,475 / 2,552,830 | 2,925 / 2,924 |
| WP179 weighted | 25.16 / 25.15 | 3,088,593 / 3,088,557 | 2,925 / 2,925 |

The means improved by 7.1% for Mandelbrot and 15.1% for Dhrystones.
MFLOPS was effectively unchanged. The control image built from the
new defaults matched the previous explicit WP178 image apart from its
timestamp and build ID. All six Wi-Fi trials returned to recovery
without reported throttling. Peak sampled temperature was 48.3 °C.
The short Processor and Memory tests were followed by the application
and self-modifying code checks below.

#### WP179 compatibility checks

On Apple silicon, `bash scripts/test-cm5-perf.sh` now alternates joined
and ordinary exits in the generated AArch64 code. Both starting phases,
all 33 budgets and all 16 NZCV combinations passed (1,056 walks). The
test checks the next guest PC, last block, entry pointer and residual
budget. Dropping a cached back edge and publishing different code at the
same guest PC also passed.

The native 68060 regression passed with CM5_LIVE_SWEEP=1. Joined and
unjoined Mandelbrot replays agreed on update counts, escapes and hashes
through zoom 750. This checks loop joining separately from the weighted
exit tests. The hosted MMU suite passed its linked self-modification,
interrupt and protection cases on both 4 and 8 KiB pages. These use
the MMU model, so they do not cover the full Hybrid application path.

The first read-only CM5 trial at 5066251 passed ADoom demo3 at 48.53 fps
(1,539 realtics). The Mac slept during Silkcut. After reconnecting to
recovery, the same signed payload was used to restart at Silkcut. The
incomplete run is excluded. This was one completed pass across two boots.

| Guest | Seconds | Frames | Peak °C | Return code |
| --- | ---: | ---: | ---: | ---: |
| ADoom | 49.705 | 2,523 | 42.2 | 20 |
| Silkcut | 355.687 | 17,780 | 48.3 | 0 |
| Ocean Machine | 374.758 | 18,750 | 50.5 | 0 |
| Starstruck | 400.659 | 20,085 | 53.2 | 0 |
| Rift | 322.816 | 16,136 | 51.6 | 0 |

Frames are board frame-counter deltas including launch and exit.
Speed, Tone and all 11 Hybrid checks passed, with all 11 checks
repeated successfully after Rift. All four demos had changing pictures
and non-silent audio samples, including Silkcut past 300 seconds.
All four returned with 1,964,584 bytes of free Chip RAM, 1,675,078,328
bytes of free Fast RAM, 16 free parent signals and no ASL opens.

The ADoom validator accepts code 20 with the complete timedemo record
(2,134 gametics here). Board frame counts include loading and exit.

The separate State of the Art floppy trial reached the final SKID ROW
card. The 24 sampled pictures included intact dancer silhouettes and
the closing card. The trial peaked at 51.6 °C. Sampled audio activity
does not establish continuous synchronisation. The resumed batch and
floppy trial both returned to recovery with no reported throttling.

CM5_FP_LINK now follows CM5_RELAXED_FP64 by default on CM5. The default
lab image matched the explicitly enabled payload after excluding the
build ID and timestamp. Separate builds confirmed CM5_FP_LINK=OFF,
CM5_RELAXED_FP64=OFF and CM5_FP_LOOP_JOIN=OFF each omit weighted
chaining. EMU68_CHAIN=ON retained standard chaining. To upgrade an
existing direct CMake build, explicitly set -DCM5_FP_LINK=ON or use a
fresh build directory. The kernel build script refreshes the option.

### WP180–185 — counted mixed floating-point loops

Relaxed Hybrid with CM5_FP_LOOP_JOIN now recognises a counted loop
containing a pair of independent products, an addition, an immediate
compare with a forward FBGT, and a second register expression. The
integer tail must be ADDQ.L #1, MOVEQ of a positive bound, CMP.L and a
short BNE to the start of the pair. Recognition uses the translated
operations and the actual branch displacement. It does not depend on
guest addresses, a particular register assignment or a benchmark score.

* WP180 adds per-frame hardware counter samples to the private live
  profile. The emulation core reads the PMU at the first dispatch and
  refreshes the final sample during row 199. Events 2–5 count retired
  instructions, predicted branches, branch mispredictions and L1
  instruction-cache refills. The cycle count uses PMCCNTR. Differences
  use the low 32 bits, so use short windows without counter wrap ambiguity.
* WP181 reuses the entry tests for guest and host control, active FPU,
  register shadows and invariant inputs. Repeats still check the pair's
  inputs for zero or magnitudes in [2^-30, 2^29). The products then fit
  the ordinary range test. A loop-carried accumulator outside this proof
  prevents folding.
* WP182 forwards moves to destructive arithmetic and keeps speculative
  results in scratch FP registers until the escape condition is known.
* WP183 delays final FP status, FPIAR and PC updates until the ordinary
  tail of the last committed iteration. That tail also computes integer
  flags including X. A failed speculative comparison or range guard
  leaves the previous update intact for the normal exit and replay.
* WP184 emits a local register-only back edge. Every repeat polls IRQ
  and throttle and accounts for the guest instructions it executes.
  Debug hooks, unsupported control flow and insufficient code space
  retain the existing path.
* WP185 issues a third independent product alongside the first two
  when its sources are already validated. Each FSGLMUL still uses a
  double product followed by binary32 rounding and widening. The
  addition order is unchanged. There is no fused multiply-add.

Strict Hybrid and the MMU model do not use this optimisation. Set
CM5_FP_LOOP_JOIN=OFF to disable both joining and the compact loop.
CM5_FP_LINK controls inter-block chaining separately.

#### Reproducing the comparison

Use the WP178 live trial procedure with RetroBench32 1.22. With the
trial still connected, use a single controller and a fresh output file.

```sh
python3 -B tools/lab/live_mandel.py --pmu --host "$CM5" --key "$KEY" live185.bin > live185.csv
python3 -B tools/lab/live_mandel.py --pmu live185.bin > decoded185.csv
CM5_LIVE_SWEEP=1 bash scripts/test-m68060.sh
```

The original 184-word report remains available without --pmu.
The 189-word report adds five counters. Use CM5_LIVE_PROFILE=OFF for
scoring. Never publish the private disk or trial kernel.

The Mac harness compared 8,192 register and exit cases, including
a different bound, counter, threshold and product dependency. It
also checked 192 count, escape, interrupt and throttle cases. With
FP64 offsets, the five-step replay now reaches zoom 1140. All 229
update counts, escape counts and iteration hashes matched the
unjoined path. The first 151 also matched the saved WP179 replay.
On the Mac, median time per test at zooms 120–650 fell from 8.09
to 5.73 ns in paired runs of the native pixel harness.

#### BCM2712 live results

Medians over the same 107 bounded frames (zooms 120–650, step 5).
The first compact prototype schedules only the two reduction products.
Its old buffer filled at 192 frames. All rows below use the shared
window. The final profile recorded 228 frames through zoom 1135 with
zero software FP runs.

| Per frame | WP179 | Compact prototype | WP185 |
| --- | ---: | ---: | ---: |
| Window, ms | 40.4683 | 28.3581 | 26.4377 |
| Cycles | 97,123,761 | 68,059,218 | 63,450,201 |
| Retired instructions | 349,208,704 | 154,097,911 | 154,095,738 |
| Predicted branches | 71,702,823 | 31,180,042 | 31,174,088 |
| Branch misses | 68,570 | 68,465 | 66,584 |
| L1I refills | 93 | 79 | 67 |
| Dispatcher visits | 3,931 | 1,988 | 1,988 |
| Profiled Mandelbrot fps | 25.14 | 35.49 | 37.99 |

The bounded window shortened by 34.7%. The last scheduling change
removed another 6.8% of the prototype's time with nearly the same
instruction count. Instruction fetch misses were already rare. These
measurements include guest loop control and the profiler itself.
They do not isolate the latency of an individual FP instruction.

#### RetroBench32 1.22 with the live profiler disabled

| Relaxed Hybrid | Mandelbrot fps | Dhrystones | MFLOPS |
| --- | --- | --- | --- |
| WP179 earlier reference | 25.16 / 25.15 | 3,088,593 / 3,088,557 | 2,925 / 2,925 |
| WP185 | 38.01 / 38.00 | 3,084,273 / 3,085,311 | 2,926 / 2,927 |

Mandelbrot improved by 51.1% on the two-run means. Dhrystones were
0.12% lower and MFLOPS 0.05% higher. The CM5 ran the Processor and
Memory test twice in a single unprofiled boot. Peak sampled temperature
across the four trials was 46.6 °C with no reported throttling.
The compatibility evidence here covers the Mac regressions and the
RetroBench32 workload. The separate application pass is documented below.

#### WP185 compatibility pass on CM5

Read-only Wi-Fi trials of 0c3f4c5 used the default relaxed 68060
Hybrid build with loop joining and weighted chaining enabled. Live
and pixel profiling were off. The five jobs ran once on the same
guest. The guest timers include launch and exit. Board frame counts
include display refreshes and differ from the ADoom timedemo score.

| Job | WP179 seconds | WP185 seconds | WP185 board frames | Peak °C |
| --- | ---: | ---: | ---: | ---: |
| ADoom | 49.705 | 49.684 | 2,486 | 42.8 |
| Silkcut | 355.687 | 355.687 | 17,774 | 48.3 |
| Ocean Machine | 374.758 | 374.777 | 18,718 | 48.3 |
| Starstruck | 400.659 | 397.174 | 20,104 | 49.9 |
| Rift | 322.816 | 322.455 | 16,130 | 48.8 |

ADoom again returned the full 2,134 gametics in 1,539 realtics
(48.53 fps). All four demos returned zero, with changing pictures
and non-silent samples. Silkcut passed its late capture check.
The batch verifier checked all 31 capture pairs. Each demo released
memory back to 1,964,584 free Chip bytes and 1,675,078,328 free Fast
bytes. The parent retained 16 free signals and zero ASL opens.
All 11 guest CPU checks passed both before ADoom and after Rift.
The closing CPU counters showed zero mapped dispatches, faults
and bad exits. Speed and Tone passed.

State of the Art ran once in a separate read-only floppy trial.
Of 24 picture and audio pairs, 14 pictures were distinct and
nonuniform and 13 audio samples were non-silent. The final SKID ROW
card matched WP179 pixel for pixel. The hand and dancer outlines
looked intact in the sampled frames. Both trials returned to recovery
over Wi-Fi. Peak recorded temperature was 50.5 °C with no reported
throttling. This single pass sampled playback and did not measure
continuous audio synchronisation or long-term stability.

The live batch used a temporary wrapper for the closing checks.
The integrated runner was then tested by replaying the saved batch
on the Mac and comparing its CSV with the live results.

### WP186–191 — alternating floating-point registers

The default relaxed Hybrid loop now alternates two register sets.
The inputs, rounding order and escape comparison are unchanged. The
strict and MMU paths do not emit this loop.

* WP186 measures the generated repeat path and compares live PMU
  samples at matching depths. The Mac test prints the normal nonzero
  path when Capstone is installed. The counts below exclude entry,
  exit and exceptional paths. Control includes polling and accounting.
* WP187 moves the signed-zero check out of line. A failed exponent
  check only rejoins for either sign of exact zero. On its own this
  removed four instructions but made the CM5 slower.
* WP188 computes the next expression before branching on the escape
  condition. Only the inactive bank changes until the comparison succeeds.
* WP189 forwards copies into destructive arithmetic. A register refers
  to the previous bank until its first definition in the new one.
* WP190 emits two iterations per back edge, reversing the register
  roles on the second pass. Every iteration still checks its bound,
  interrupts, throttle, magnitudes and escape condition. The counter
  stays in X0 until exit. A side exit restores the last committed
  values before the original status, FPIAR, PC and integer tail.
* WP191 tested a paired NEON square using ZIP1, FMUL.2D, FCVTN and
  FCVTL followed by lane extraction. Both lanes retain the original
  FP64 multiply and single rounding. The cross product stays scalar.

| Repeated path | Validation | FP arithmetic and compare | Transfers | Control | Total |
| --- | ---: | ---: | ---: | ---: | ---: |
| WP185 | 14 | 15 | 5 | 11 | 45 |
| WP187 | 10 | 15 | 5 | 11 | 41 |
| WP188 | 10 | 15 | 9 | 10 | 44 |
| WP189 | 10 | 15 | 7 | 10 | 42 |
| WP190 | 10 | 15 | 0 | 9.5 | 34.5 |
| WP191 NEON prototype | 10 | 12 | 2 | 9.5 | 33.5 |

These are instruction counts per successful repeat, averaged over
the two banks where applicable. They do not assign elapsed cycles
to individual instructions. On Apple silicon the WP185 and WP190
native harnesses took 5.37 / 5.44 and 5.01 / 5.10 ns per test
respectively in forward and reverse order at zooms 120–650.

#### Very small coordinates

The first scalar trial reached zoom 1210. From zoom 1145 it spent
64,000 column runs and 200 row runs per frame in software. The
scale no longer fits normal binary32. FSGLMUL retains
24 significant bits with an extended exponent. The original profile
decoder rounded the exponent to binary32 as well and rejected the
captured scale at zoom 1150.

The FP64 offsets path now rounds the exact product of truncated
integer and register operands to 24 bits using nearest-even directly
in the binary64 encoding. For operands down to 2^-256 the product
is either zero or normal in binary64. The enlarged offset range
requires an immediate of magnitude at least 2^-60, large enough
that adding the tiny term rounds identically even at extended
precision. Other offsets keep the old guard. The decoder rounds
the significand separately for the scale and its repeated factor.

Run the following on Apple silicon and on a saved WP180 PMU capture.

```sh
CM5_LIVE_SWEEP=1 bash scripts/test-m68060.sh
python3 -B tools/lab/live_mandel.py --pmu --bounded live.bin
```

The Mac replay compares 320 depths through zoom 1595 and checks
47,320 tiny coordinates against the software engine. The register
tests compare instruction counts, both bank exit parities and 1,284
additional small products, including halfway cases. The bounded
report requires exactly one copy of each of the 107 depths from
120 to 650. Per-update costs include pixel setup and dispatch and
use the replay's 3,072,000 updates per frame.

#### RetroBench32 1.22 on BCM2712

The CM5 used signed, fan-enabled Wi-Fi trial images. Each image
returned to recovery. The WP185 reference is the saved capture from
the preceding run. The other measurements use the same ADF and
relaxed Hybrid settings. WP188 and WP189 were measured separately
on the Mac and together with WP190 on the CM5.

| Profile | Grid ms | Cycles/update | Instructions/frame | Branch misses/frame | Displayed fps |
| --- | ---: | ---: | ---: | ---: | ---: |
| WP185 | 26.4377 | 20.65 | 154,095,738 | 66,584 | 37.99 |
| WP187 alone | 27.1885 | 21.24 | 142,069,207 | 66,588 | 36.99 |
| WP190 scalar | 24.0460 | 18.79 | 122,949,198 | 2,611 | 40.29 |
| WP191 paired NEON | 27.2107 | 21.26 | 119,943,288 | 2,620 | 36.97 |
| Scalar with small-coordinate fix | 24.1556 | 18.87 | 123,269,974 | 2,615 | 41.50 |

Grid measurements are medians for zooms 120–650. The displayed
scores cover the full adaptive run. The first NEON prototype emitted
raw instruction words in host byte order and stalled on the big-endian
kernel. Using the I32 instruction emitter fixed that trial. Its
paired operations reduced the instruction count but increased time
by 13.2% relative to the matching scalar build. Only the scalar path
is retained.

The small-coordinate change costs 0.46% in the common grid window
on these runs. Over the 14 shared deep frames at zooms 1145–1210
the median fell from 38.7776 to 24.1541 ms. The final trial
recorded 250 frames through zoom 1245 with zero software FP runs.

#### Unprofiled Processor and Memory scores

| Build | Mandelbrot fps | Dhrystones | MFLOPS |
| --- | ---: | ---: | ---: |
| WP185 | 38.01 / 38.00 | 3,084,273 / 3,085,311 | 2,926 / 2,927 |
| Final scalar | 41.53 / 41.54 | 3,084,629 / 3,083,850 | 2,924 / 2,925 |

The two-run means changed by +9.29%, −0.02% and −0.07% respectively.
Each pair used one unprofiled boot. These are short benchmark runs.
The earlier WP185 application compatibility pass predates these changes.
Peak recorded temperature was 48.3 °C with no reported throttling.

#### WP191 compatibility pass on CM5

The CM5 ran commit 61b73f0 over Wi-Fi with the default relaxed 68060
Hybrid configuration. The kernels used read-only storage, fan control
and no live or pixel profiling. ADoom and the four AmigaDOS demos ran
once in the same guest session. Times include launch and exit.
Board frames are display refreshes, separate from the timedemo score.

| Job | WP185 seconds | WP191 seconds | WP191 board frames | Peak °C |
| --- | ---: | ---: | ---: | ---: |
| ADoom | 49.684 | 49.705 | 2,528 | 42.2 |
| Silkcut | 355.687 | 355.707 | 17,795 | 50.5 |
| Ocean Machine | 374.777 | 374.778 | 18,713 | 50.5 |
| Starstruck | 397.174 | 397.174 | 20,042 | 52.1 |
| Rift | 322.455 | 322.476 | 16,130 | 50.5 |

ADoom repeated the WP185 result of 2,134 gametics in 1,539 realtics
(48.53 fps). The timedemo returned its expected code 20. All four
demos returned zero with changing pictures and non-silent audio.
The late Silkcut capture showed the closing title. The batch and
reference checks verified 31 capture pairs for each build. All
five jobs matched WP185's pre-launch, cleanup and post-job memory
snapshots, including largest blocks, parent signals and ASL counts.

Speed and Tone passed. All 11 Hybrid CPU checks passed before ADoom
and again after Rift. The closing counters showed no mapped
dispatches, faults or bad exits. The controller verified return to
recovery before starting the floppy trial.

State of the Art ran once from the same private floppy image used
for WP185. Its 24 capture pairs included 13 non-silent samples and
13 distinct nonuniform pictures. The sampled dancer outlines were
intact. The SKID ROW end card matched WP185 pixel for pixel.
Recovery was verified over Wi-Fi after the floppy trial. The peak
temperature across both trials was 52.1 °C with no reported
throttling. Sampling does not establish continuous audiovisual
synchronisation or long-term stability.

### WP192–198 — scalar dependencies and pixel setup

RetroBench32 1.22, 68060 Hybrid, relaxed FP64, no MMU. The score
comes from two unprofiled Processor and Memory runs. Keep the live
profile and individual phase probes out of scoring builds.

* WP192 adds `CM5_FP_PHASES=ON` to the joined live profile. After
  the benchmark finishes, use `python3 tools/lab/pixel_phases.py
  phases.bin --host HOST --key PATH` to capture REPORT 192. Omit the
  connection arguments to replay. The ring covers the final 256
  pixels. On WP191 with probes, 255 complete intervals gave the
  following raw medians in core cycles.

| Column setup | First reduction and entry | Updates | Exit | Adjacent marker | Output to next column |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 63 | 24 | 775 | 17 | 2 | 27 |

  These are local timestamps, subject to out-of-order execution and
  probe overhead. The update interval includes guards and control.
  The output interval includes advancing to the next column. These
  measurements do not cover the whole zoom sweep.

* WP193 uses REPORT 193 in a live profile. Pass `--chains` with a
  separate capture file to read three 4096-step register-only loops
  sampled before the first frame. They save and restore host FPSR.
  The first sequence measures a dependent multiply, single rounding,
  widening, addition and subtraction. The next two include three
  parallel products with ordinary or fused doubling and addition.
* WP194 fuses doubling and adding only when the original temporary
  dies before any other read. Range checks make doubling exact.
  The product still rounds to single before use. The real-coordinate
  add then subtract retains both rounding points.
* WP195 checks an invariant input on the first bank of each pair.
  Both coordinates change in the benchmark, so both checks remain
  on every pass. A small nonzero cancellation cannot be treated as zero.
* WP196 forwards copies into first-iteration arithmetic. For bounded
  immediate offsets the JIT recovers the smaller operand by subtracting
  the larger from the sum. An unequal result signals inexact. This
  avoids a host FPSR round trip. Guards run before the first write.
* WP197 accounts for two updates together and adds one on odd exits.
  Interrupt and throttle checks remain at every boundary.
* WP198 groups all three widening conversions before the reduction.
  The two-bank loop costs 34 A64 instructions per normal update
  including 10 for validation. Four-way unrolling with fusion measured
  4.674 ns per test on the Mac against 4.426 for two banks. The
  corresponding non-fused trials measured 4.507 and 5.032 ns.
  These are single sweeps and hardware rankings can differ.

The Mac compared all 320 depths against the prior build and unjoined
execution, including iteration counts, escapes and hashes. Checks
also cover 47,320 tiny coordinates, 8192 joined traces and 512 cases
with an invariant multiplier or a later use of the doubled value.

| Live CM5 profile | WP191 | WP198 |
| --- | ---: | ---: |
| Complete frames | 250 | 261 |
| Software FP runs | 0 | 0 |
| Median grid time at zoom 120–650 | 24.1556 ms | 23.0807 ms |
| Median core cycles | 57,973,176 | 55,393,470 |
| Median instructions | 123,269,974 | 121,663,180 |
| Median dispatches | 1,988 | 1,988 |

The median window contains 107 matching frames. Each completes
3,072,000 updates. Across the 131 frames at zoom 0–650, least squares
against the Mac replay counts estimates the following costs. The fit
uses a constant per frame divided by 64,000 for the per-pixel term.
It includes shared costs. Its largest WP198 residual was 0.077 ms.

| Estimated CM5 cycles | WP191 | WP198 |
| --- | ---: | ---: |
| Per completed update | 16.52 | 15.98 |
| Per escaped pixel, extra | 74.59 | 68.18 |
| Per pixel, fixed | 113.01 | 98.96 |

The isolated dependent chain took 57,398 cycles for 4096 iterations.
Three products took 61,490 without fusion and 61,493 with fusion.
That is 14.01, 15.01 and 15.01 cycles per iteration. The fused path
did not improve this isolated CM5 measurement. The full-build
comparison measures the combined changes.

At 2.4 GHz, 50 fps permits 48 million cycles per frame or 750 per
pixel. With the fitted fixed cost, each of 48 updates would have to
take at most 13.56 cycles even before display overhead. The measured
scalar sequence exceeds this budget. The next experiment should
overlap independent pixels while retaining per-lane rounding, escape
counts and precise exits. This estimate is specific to the measured
schedule and does not establish an architectural limit.

| Unprofiled RetroBench32 | WP191 run 1 | WP191 run 2 | WP198 run 1 | WP198 run 2 |
| --- | ---: | ---: | ---: | ---: |
| FPU Mandelbrot fps | 41.53 | 41.54 | 43.41 | 43.42 |
| MFLOPS | 2924 | 2925 | 2925 | 2925 |
| Dhrystones | 3,084,629 | 3,083,850 | 3,088,579 | 3,088,062 |

Mean throughput improved 4.53%. Reaching 50 fps requires another
15.17% increase. The three new Wi-Fi trials peaked at 48.3 °C with
no reported throttling. This was a targeted performance check.
The wider demo corpus was outside this run.

### WP199 — independent NEON pairs

The relaxed Hybrid JIT can execute two independent invocations of
a bounded register recurrence in two FP64 lanes. Build with
`CM5_FP_PAIR=OFF` for the WP198 scalar path. Pairing requires both
relaxed FP64 and loop joining. Strict execution is unchanged.

The translator checks the two-square reduction and update dataflow,
including register aliasing and liveness. It uses no guest addresses,
disk identifiers, image dimensions or fixed iteration limit. The
guest executes its own setup, first update, loop tail and output.
The fast path requires a fresh counter and coordinates equal to
the invariant offsets after the first update. Lane zero uses those
coordinates. Lane one extrapolates the first coordinate from the last
two invocations and holds the second constant.

* Each product multiplies in FP64, narrows once to FP32 and widens.
  The two additions for the imaginary component are equivalent to the
  scalar fused doubling and addition because doubling is exact within
  the guarded range. The real component keeps add and subtract separate.
* The comparison threshold and input bounds keep subsequent accepted
  coordinates below 2^26. Both lanes check the minimum magnitude before
  each new update. Either escape or a failed guard discards speculative
  state and resumes the scalar implementation after the first update.
* Only a pair that completes the entire bound saves the second result.
  The next use requires matching finite nonzero coordinates, threshold
  and repeat count. The saved result contains all five written registers.
  A hit still checks interrupts and throttle at every guest boundary.
  The scalar tail supplies status, PC and FPIAR. No speculative memory
  operations touch guest data.
* Repeated divergence made the initial implementation slower at some
  shallow depths. A failed minimum-magnitude or escape test now selects
  scalar execution for the next 32 eligible invocations. The execution
  core keeps this state in 88 private bytes per CPU.

The Mac compared all 320 zoom depths with WP198 and unjoined execution.
The native suite checks 2048 full-state pairs including 896 deliberate
hits with distinct inputs, near misses, IRQ, throttle and early exits.
A separate test forces only the predicted lane to escape and checks
the exact point at which pairing resumes.

Because the faster build exceeds the 320-frame device profile, a
temporary Mac replay also compared depths 1600 through 1800 in steps
of five against unjoined execution. All 41 extra depths matched.
The standard Mac sweep's median time per test at depths 120–650 was
4.561 ns for scalar and 3.336 ns for paired execution.

| CM5 live profile | WP198 | Initial pair | With cooldown |
| --- | ---: | ---: | ---: |
| Recorded frames | 261 | 320 | 320 |
| Software FP runs | 0 | 0 | 0 |
| Maximum grid ms at zoom 0–115 | 23.119 | 32.619 | 21.597 |
| Median grid ms at zoom 120–650 | 23.081 | 18.437 | 18.402 |
| Median grid ms at zoom 655–1300 | 23.136 | 16.408 | 16.374 |
| Median cycles at zoom 120–650 | 55,393,470 | 44,249,853 | 44,165,322 |
| Median instructions at zoom 120–650 | 121,663,180 | 82,105,051 | 82,434,646 |

The 50 fps target applies to the overall RetroBench32 1.22 score.
Frame times vary with prediction accuracy. In the separate live
profile, 44 of 320 pixel grids exceeded 20 ms and the slowest took
25.989 ms. The grid excludes display work. There is no guarantee
that every frame meets the deadline.

| Unprofiled CM5 over Wi-Fi | WP198 run 1 | WP198 run 2 | WP199 run 1 | WP199 run 2 |
| --- | ---: | ---: | ---: | ---: |
| FPU Mandelbrot fps | 43.41 | 43.42 | 57.11 | 57.08 |
| MFLOPS | 2925 | 2925 | 2926 | 2926 |
| Dhrystones | 3,088,579 | 3,088,062 | 3,099,463 | 3,100,122 |

The two-run mean rose 31.51% to 57.095 fps. Both runs used the same
unmodified private ADF and signed trial build with live profiling
disabled. The three WP199 trials peaked at 47.2 °C without reported
throttling. This is targeted testing. A full demo compatibility
pass remains separate.

### WP200 — WP199 compatibility on the CM5

One Wi-Fi pass tested fbee020 with relaxed FP64, paired NEON execution,
68060 Hybrid, fan control, read-only storage and profiling off. The
timing reference is the previous complete WP191 pass. Seconds include
launch and exit. Board refreshes are independent of ADoom's own rate.

| Job | WP191 seconds | WP200 seconds | Refreshes | Peak °C | Captures |
| --- | ---: | ---: | ---: | ---: | ---: |
| ADoom | 49.705 | 49.684 | 2,511 | 41.1 | 2 |
| Silkcut | 355.707 | 355.687 | 17,774 | 46.1 | 8 |
| Ocean Machine | 374.778 | 374.757 | 18,728 | 46.6 | 7 |
| Starstruck | 397.174 | 397.153 | 20,188 | 47.7 | 8 |
| Rift | 322.476 | 322.435 | 16,121 | 45.5 | 6 |

ADoom completed 2,134 gametics in 1,539 realtics (48.53 fps), matching
WP191. The timedemo used its expected exit code 20. All four demos
returned zero with distinct pictures and non-silent audio samples.
All pre-launch, cleanup and post-job memory snapshots matched WP191,
including the largest free blocks, signal masks and ASL references.
All 11 Hybrid CPU checks passed before ADoom and after Rift. The
closing counters recorded zero mapped dispatches, faults or bad exits.

The saved-results audit previously covered only the five jobs. The
new control check also validated both CPU reports, Speed and Tone
against the saved guest text, result records and captures. The Mac
replayed all four controls and 31 job captures after the hardware run.

State of the Art ran once from the same write-protected disk as
WP191. Its 21 capture pairs contained 13 distinct nonuniform
pictures and 13 non-silent audio samples. The early and late dancer
outlines looked intact and the final SKID ROW card matched WP191
pixel for pixel. The two trials returned to recovery. Peak recorded
temperature was 48.3 °C with no reported throttling. These spot
checks do not establish uninterrupted audiovisual synchronisation
or long-term stability. The fan changes were tested separately.

### Register FCMP at block entry — headless compatibility

One unattended CM5 Wi-Fi pass of `f88a130` used the default accelerated
register comparisons, relaxed FP64 Hybrid, paired NEON, exit chaining off,
read-only guest storage and automatic fan control. The reference is the
previous WP200 corpus run, not a controlled comparison of FCMP alone.

| Job | WP200 seconds | FCMP seconds | Change (ms) | Peak °C | Captures |
|---|---:|---:|---:|---:|---:|
| ADoom | 49.684 | 49.664 | −20 | 62.6 | 2 |
| Silkcut | 355.687 | 355.708 | +21 | 67.0 | 8 |
| Ocean Machine | 374.757 | 374.758 | +1 | 67.0 | 7 |
| Starstruck | 397.153 | 397.174 | +21 | 67.5 | 8 |
| Rift | 322.435 | 322.435 | 0 | 66.4 | 6 |

ADoom ran 2,134 gametics in 1,538 realtics (48.56 fps versus 48.53).
Durations include launch and exit. The four demos returned zero and each
had distinct pictures and non-silent samples. Speed, Tone and both CPU
probe runs passed. The closing CPU report recorded zero faults and bad
exits. The offline audit checked 31 capture pairs and all four controls.
Every recorded memory, ASL and signal field at launch, cleanup and exit
matched WP200. The periodic Silkcut captures missed the precise opening
door movement. See [the dedicated door tests](CM5.md#silkcut-opening-doors-on-68060-hybrid).

State of the Art booted once from the write-protected floppy. The 18
capture pairs included 14 distinct nonuniform pictures and 13 non-silent
samples. Sampled dancer outlines looked intact. The final SKID ROW
card matched the reviewed RGB hash. The floppy trial peaked at 67.0 °C.
The observation and offline audit now check reported fan faults and
tach feedback on PWM-capable boards, allowing a stopped fan at zero drive.

Both trials returned to recovery without reported throttling or fan
faults. A single pass with periodic captures cannot establish long-term
stability, every animation frame or continuous audio synchronisation.
