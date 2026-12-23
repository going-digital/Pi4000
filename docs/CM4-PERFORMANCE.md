# Measuring Emu68 on CM4

The CM4, Pi 4 and Pi 400 share the Pi 4 kernel. These build switches
default to OFF and are ignored by the Pi 3 build. Measure on a CM4 before
choosing release defaults. No CM4 speedup has been measured yet.

| Switch | Effect | Useful comparison |
| --- | --- | --- |
| `CM4_PERF` | Reports guest MIPS in the HUD and emits CM4 counters once per second via the debug console and existing logger. | Enable for both sides of a comparison. |
| `CM4_REVALIDATE` | Saves the first stale PC match during lookup. An exact key still wins. A translation entirely in fixed Kickstart ROM can be promoted from the preceding epoch after a frame request if both JIT controls match. | Run a ROM-heavy workload and check self-modifying RAM code such as the Turrican 3 mixer. Leave disabled for remapped ROM. |
| `CM4_CODEGEN` | Recognises logical immediate masks by their bit transitions and emits one or two non-flag-setting AArch64 immediate instructions for larger BRA, BSR and Bcc PC adjustments up to ±0xffffff. | Compare cold translation time and warm branch-heavy loops. |
| `CM4_TUNE_A72` | Tunes native compiler scheduling for Cortex-A72 in place of the inherited Cortex-A76 setting. Keeps the instruction set unchanged. | Measure separately from JIT-generated code. |

The frame request still invalidates the instruction cache, fast lookup
table and last PC. Writable memory still passes through the original
verifier, and uncached execution retains CRC checks. Neither CPU writes
nor DMA writes are assumed to be tracked.

The CM4 Hardware Video Scaler reads display lists directly. The CM5
software framebuffer scaler would add a redundant copy here. Profiling
instead times calls to the display-list submission path inside the display
lock, including HUD work, redraws and early exits. It excludes waiting for
the lock and asynchronous scanout. Use HUD FPS for frame rate.

## Reproduce a comparison

Run from the repository root with the usual cross toolchain. Each build
overwrites the local kernel image, so save each variant separately.

```sh
scripts/test-cm4-perf.sh
PI=4 CM4_PERF=ON bash scripts/build-kernel.sh
cp work/build/Emu68-pi4.img work/build/cm4-reference.img
PI=4 CM4_PERF=ON CM4_REVALIDATE=ON CM4_CODEGEN=ON CM4_TUNE_A72=ON bash scripts/build-kernel.sh
cp work/build/Emu68-pi4.img work/build/cm4-candidate.img
```

Keep the ROM, guest disk, display mode, cooling, clock and LED settings
identical. Disable the guest speed limiter for throughput tests. Capture
the debug console or save the existing logger's `amiga/sys/log.txt` after
each run. Measure boot separately. For steady state, collect 10 warm-up
samples and 60 workload samples per run. Alternate build order and repeat
three times. Try each optimisation individually to attribute changes.

```sh
scripts/cm4-report.py --skip 10 reference.log candidate.log
```

Each line covers the preceding `ms`. The report sums `last`, `lru`,
`hash` and `rom` as fast dispatcher paths. Directly chained jumps are
excluded. `epochs` counts observed frame requests, which can coalesce.
`verify` includes uncached checks, `rejected` counts failures and
`translate` counts translation requests. The three `_us` totals cover
verification, translation and display submission. `frames` counts calls
to the submission path. Timings on separate cores can overlap. MIPS is
sampled at frame requests, so discard intervals spanning pauses or resets.

The host tests cover ROM eligibility, all 1,302 valid logical immediate
masks, random words, PC adjustments and log parsing. Confirm any gains
with profiling disabled and an independently timed guest benchmark.

See the [benchmark suite](../benchmarks/README.md) for pinned downloads, AmigaDOS launchers and per-run CSV reports.

For Mac preflight checks, run `scripts/test-cm4-perf.sh --copperline BenchBoot Kickstart.rom results` with a freshly prepared system. See the [Copperline regression guide](../benchmarks/README.md#copperline-regression-on-macos).
