# Pi4000 benchmark suite

See [PAL A500 hardware comparisons and 68000 exceptions](../docs/Reference000.md) for WP55 and WP56.
See [Agnus bus arbitration](../docs/AgnusDMA.md) for WP57.
See [Copper WAIT and SKIP timing](../docs/Copper000.md) for WP58.
See [Blitter completion and interrupts](../docs/Blitter000.md) for WP59.
See [Denise bitplane reload and display timing](../docs/Denise000.md) for WP60.
See [Sprite attachment and collisions](../docs/Sprites000.md) for WP61.
See [Mid-line collision reads](../docs/Sprites000.md#wp62--mid-line-collision-reads) for WP62.
See [Blitter startup under bitplane contention](../docs/Blitter000.md#wp63--startup-under-bitplane-contention) for WP63.
See [Copper blitter timing](../docs/Blitter000.md#wp64--copper-blitter-timing) for WP64.
See [Stock accuracy and remaining measurements](../docs/StockPriority1.md) for WP65–75.
See [Full PAL A500 photo corpus](../docs/Corpus000.md) for WP76.

For stock 68000 tests see [OCS/ECS qualification on Mac and CM5](../docs/StockCM5.md).

Use a dedicated test system. This suite downloads pinned releases into
ignored local storage, stages AmigaDOS launch scripts and converts marked
Pi4000 performance logs to CSV. It never writes a card, flashes a board or
changes the source Workbench installation. The guest executes third-party
programs with access to mounted Amiga volumes. Disconnect valuable volumes
and use expendable copies. Keep all downloaded software local.

For the Mac-only 68000 boot and timing suite, see [A500, A500+ and A600](../docs/A500.md).

## Prepare on the host

Use Python 3.11+, curl, Lhasa (the `lha` command) and xDMS (`xdms`).
From the repository root run the following commands.

```sh
python3 -B benchmarks/test_suite.py
python3 benchmarks/suite.py fetch
python3 benchmarks/suite.py verify
python3 benchmarks/suite.py prepare --system /path/to/Workbench-copy
```

The downloader verifies [SHA-256 pins](releases.json) before caching and
again before extraction. Re-running fetch reuses verified files. If a
mirror changes, inspect the new release before changing the pin. A cache
can be shared between branches with `--cache /absolute/path` **before**
the subcommand. Preparation requires a fresh output directory. Use
`--output work/bench/second` for another build. The default is
`work/bench/stage`.

Use a working folder-backed AmigaOS 3.1 system with a standard Shell,
commands and an S:Startup-Sequence that executes S:User-Startup. The
optional `--system` argument makes a private copy named BenchBoot and
appends a one-shot hook to its User-Startup. Check for early exits from
custom startup scripts. Copy BenchBoot to `amiga/hdd/BenchBoot` on the
test medium and select that folder as the boot volume. The hook starts
the batch before LoadWB and creates SYS:Bench/started to prevent a loop
after a crash. Use a fresh copy for each trial.

Without `--system`, copy the generated Bench drawer to the root of a
folder-backed SYS: and run `Execute SYS:Bench/batch` in AmigaShell. The
kernel sees marker file creations through the Pi4000 directory handler.
An HDF or RAM disk bypasses this mechanism.

## Copperline regression on macOS

Run the existing branch performance tests without arguments for the CPU,
graphics (CM5), parser and offline launcher tests. Add `--copperline` to
run two AmigaDOS checks using the Mac app. This is an opt-in local test
because it requires your own Workbench folder and matching Kickstart ROM.
The runner never uses a physical disk. It makes a temporary 64 MiB FFS
hardfile per check, so use a compact system with FFS-compatible filenames
and enough space for a workload. The nonessential long-named Ocean Machine
JPEG is omitted from this temporary copy.

Install Copperline.app and put amitools' xdftool on PATH. These commands
use one round to keep the real timedemo check short. Use a fresh stage
and results folder each time. Old launchers and previously staged ADoom
executables lack the result capture changes.

```sh
python3 -m venv work/bench/venv
. work/bench/venv/bin/activate
python3 -m pip install amitools==0.10.2
python3 benchmarks/suite.py fetch
python3 benchmarks/suite.py prepare --system /path/to/Workbench-copy --repeat 1 --output work/bench/mac
scripts/test-benchmarks.sh --copperline work/bench/mac/BenchBoot /path/to/kick.rom work/bench/results
```

The same arguments work with the branch's `scripts/test-cm4-perf.sh` or
`scripts/test-cm5-perf.sh`. The tests stop on failure. A successful
workflow produces two result directories.

- **flow** runs the generated batch with tiny stand-in executables. A
  successful command, an intentional return code of 10 and a Doom command
  returning zero without producing a score exercise three different paths.
  The runner checks every start and expected end or failure marker.
- **doom** runs the actual staged executable with rendering enabled. It
  requires matching start and return markers, DEMO3 at 320×200 in native
  PAL mode, a positive frame count and exactly one complete score per run.
  Allow several minutes per round. The default capture deadline is 240
  emulated seconds per round, followed by hardfile inspection.

For individual tests, run a launcher directly. For example, to inspect
Starstruck after 105 emulated seconds use the following command.

```sh
python3 -B benchmarks/copperline.py star --boot work/bench/mac/BenchBoot --rom /path/to/kick.rom --out work/bench/star --seconds 105
```

The app path defaults to `/Applications/Copperline.app/Contents/MacOS/copperline`.
Use the runner's `--app` option for a different executable. The profile
uses a PAL A1200, 68030 with FPU, 2 MiB Chip RAM, 128 MiB accelerator RAM,
JIT off and muted audio. The synthetic check uses 25 MHz, the real launch
defaults to 100 MHz. The app tested was 1.0.0-rc.1. Other jobs require
manual review of the frame and markers. A launch is not evidence of
complete playback, correct sound or visual accuracy. State of the Art
uses a separate disk boot. Copperline cannot exercise Pi4000's firmware
counters, directory handler or physical I/O.

### Full PAL demo captures

Use the single-round stage above and a separate A500 Kickstart 1.3 ROM.
Allow roughly 1 GiB for retained results, plus temporary disk space.
The tests run sequentially and can take over an hour.

```sh
python3 -m pip install numpy 'Pillow>=9.1'
scripts/test-benchmarks.sh --demos work/bench/mac/BenchBoot /path/to/A1200.rom work/bench/mac/state.adf /path/to/A500.rom work/bench/av
```

This runs the optional analysis tests and all five captures, continuing
after individual failures. State of the Art boots its write-protected
disk on an A500 OCS. The four TBL demos use the A1200 profile above with
audio enabled. Rift uses a 68040 at 80 MHz because a 68030 at 100 MHz
stalled at the title while the soundtrack continued. To rerun just Rift:

```sh
python3 -B benchmarks/copperline.py rift --av --mhz 80 --boot work/bench/mac/BenchBoot --rom /path/to/A1200.rom --out work/bench/rift
```

Capture limits are 380 nominal seconds for disk boot and 540 for each
launcher. Override with `--seconds` for individual runs. Each nominal
second requests 50 frames. Copperline rc.1 writes simultaneous 44.1 kHz
float stereo and PAL frames at about 49.92 Hz. The analyser records
64×48 RGB statistics for every frame in visual.csv, keeps a JPEG every
50 frames and discards temporary PNGs. Inspect analysis.json and
frames/ alongside audio.wav. Times use the measured audio duration.

* The launcher check requires exactly one start and matching return.
  A missing return exits nonzero even if an intentional end screen is
  visible. Inspect it before classifying a hang. Disk boot has no return
  marker and always needs a visual ending check.
* Silent runs and clock disagreement above 100 ms fail. Review still
  intervals of at least four seconds with three seconds of sound,
  internal quiet gaps of at least 0.5 s, dark intervals of at least one
  second and consecutive large frame changes. The audio detector removes
  DC per channel in 100 ms blocks. Loaders, titles and strobe effects
  can trigger these flags. A successful exit still requires review.

For optional cue matching, decode an independently timed local recording
with a common start for sound and picture. Use the same demo edition
and framing where possible.

```sh
ffmpeg -i reference.avi -map 0:a:0 -ac 1 -ar 8000 -f s16le ref.pcm -map 0:v:0 -vf fps=10,scale=32:24:flags=area -pix_fmt gray -f rawvideo ref.gray
python3 -B benchmarks/avcheck.py work/bench/av/star ref.pcm ref.gray
```

comparison.json records ten-second audio matches as capture time,
reference time and similarity. Omit ref.gray for audio only. Scene rows
give capture time, expected reference time from sound, matched picture
time, difference in seconds and similarity. Positive means the captured
picture is ahead relative to the reference. The matcher assumes the AGA
letterbox, rejects weak or repeated cues and flags median offset or
first-to-last quartile movement of 250 ms or more for review. Check
coverage and edition differences before attributing offsets to emulation.
This cannot certify frame-perfect sync, catch every short-lived defect
or predict timing on CM hardware. Keep media and captures outside Git.

### Why ADoom needs a special launcher

The native screen requester blocks unattended runs. The launcher selects
PAL low resolution explicitly and uses `-forcedemo` for the pinned
shareware 1.9 demo with ADoom's 1.10 engine. The embedded DEMO3 is used
even if the log mentions a missing standalone demo3.lmp.

ADoom 1.4.1 prints the result through its error path, opens the Amiga
console directly and returns a failure code even for a completed timedemo.
Shell output redirection alone misses the score. During preparation
`capture_doom_errors` checks the extracted executable's SHA-256, then
changes only the staged CLI error stream to open `RAM:PB-Doom.err`
as a new file. The original archive stays untouched. The temporary
filename is reserved for this test. The change appends a string to the
code hunk, adjusts its two size fields and redirects the CLI file open.
It leaves the renderer, game logic and timer unchanged. No executable or
modified game data belongs in Git.

The launcher clears the scratch result before each invocation and uses
AmigaDOS Type and Search to save and check the score. Keep both commands
available on the system path. `doom-N.log` contains startup and render
statistics. `doom-N.txt` contains the score, normally prefixed with
`Error:`. The reporter requires 2,134 gametics and positive realtics.
Never compare the Copperline-only FPS in result.json with board performance.

## Workloads

The batch runs ADoom, Silkcut, Ocean Machine, Starstruck and Rift in
that order, three rounds by default. Change this with `--repeat 1` to
`--repeat 9`. To launch one workload, use `--system ... --job doom` or
run `Execute SYS:Bench/run-doom` manually, substituting any ID below
except state. A command returning WARN or worse emits a failure marker. Doom uses the score check above instead of its return code.
The script continues if the Shell regains control. Some applications
require input to exit or select a mode. Crashes and hangs need a reset.
There is no unattended reset or image/audio correctness oracle.

| ID | Source and test |
| --- | --- |
| doom | [ADoom 1.4.1](https://aminet.net/package/game/shoot/ADoom-1.4.1) with the [Doom 1.9 shareware IWAD](https://deb.debian.org/debian/pool/non-free/d/doom-wad-shareware/). Native 320×200, sound effects disabled, timedemo demo3. Keep the doom-N.txt outputs with the matching capture. |
| silk | [Silkcut](https://www.pouet.net/prod.php?which=12034), final Amiga release. Check timing and effects. |
| ocean | [Ocean Machine](https://www.pouet.net/prod.php?which=16337), final Amiga release. Check transitions and music sync. |
| star | [Starstruck](https://www.pouet.net/prod.php?which=25778), 2018 final. Its notes request roughly 50 MB Fast RAM, 2 MB Chip RAM, AGA and 68060. |
| rift | [Rift](https://www.pouet.net/prod.php?which=62977), final Amiga release. The launcher sets a 100000-byte stack as in Start. |
| state | [State of the Art](https://www.pouet.net/prod.php?which=99) is a separate boot disk. Prepare converts DMS to state.adf. Copy into amiga/adf, boot DF0 separately, trim the log to the same scene and use `--manual state-1`. |
| sysinfo | [SysInfo](https://sysinfo.d0.se/). Start the speed test and quit manually. Treat numbers as diagnostics given the maintainer's emulator warning. |
| aibb | [AIBB 6.5](https://aminet.net/package/util/moni/AIBB_65). Select identical CPU, FPU and memory subtests manually, record the scores and quit. |
| turrican | [Turrican 3 WHDLoad installer](https://www.whdload.de/games/Turrican3.html) only. Supply your own installed game via `prepare --turrican /path/to/Turrican3` with Turrican3.slave and data. WHDLoad 17+ must be on the guest path. Check mixer fades manually on audio-capable builds. |

Start with PAL, AGA, enough guest RAM and appropriate CPU/FPU libraries.
Check the bundled readmes. A program that cannot start on the emulated
CPU is a compatibility finding. Do not count its loading time as a score.

## Capture and compare

Build the matching branch with profiling enabled, retaining the same
switches for every reference/candidate pair except the feature under test.

```sh
# cm4
PI=4 CM4_PERF=ON bash scripts/build-kernel.sh
# cm5
PI=5 CM5_PERF=ON bash scripts/build-kernel.sh
```

Capture the debug console from boot or enable the existing logger by
creating an empty `amiga/sys/log.txt` on test media before boot. Save the
log after each run. Serial capture is preferable for hangs and long runs
because the file logger buffers writes and has a size limit.

```sh
python3 benchmarks/suite.py report serial.log --build reference-REV --expect-batch 3 --results /path/to/Bench > reference.csv
python3 benchmarks/suite.py report scene.log --build candidate-REV --manual state-1 > state.csv
```

The parser ignores unmarked samples unless given a trimmed manual capture.
It skips the first sample per run to exclude the interval crossing the
start marker. Adjust with `--skip N`. CSV contains time-weighted guest MIPS,
dispatcher events per second and cumulative milliseconds per second for
verification, translation and display. CM4 counts display submission calls
and CM5 counts framebuffer copies. Neither measures actual demo FPS.
Doom FPS uses 35 × gametics / realtics from a matching timedemo output.
Use one log and fresh results directory per boot to avoid stale scores.

A returned status means only that control reached the end marker. Check
the screen and sound separately. The reporter returns nonzero for a
failure, interrupted run, no usable samples, a missing requested Doom score
or a mismatch against the requested batch order/count. Keep the partial CSV
for diagnosis. Compare medians across repeat runs with the same settings
and confirm improvements with profiling disabled.

## CM5 AmigaDOS storage and soak

Use a writable test copy of BenchBoot on a folder-backed DH0. The test
needs AmigaDOS 3.x, the five batch workloads under SYS:Bench, vasm on
the host and a CM5_PERF build with serial capture. Allow around three
hours. Disable any other automatic batch launcher during this test.

```sh
python3 -B benchmarks/cm5_storage.py prepare work/PBTrial
```

Copy the new PBTrial folder to the root of the test Workbench volume.
Keep that directory exclusively for this run. Never reuse an existing
directory. Check the files after remounting if using a USB storage gadget.

1. Start serial capture as write.log. In AmigaShell run
   `Execute SYS:PBTrial/Write`. Wait for `BENCH pb-end-compare-1`
   and the shell prompt. The writer creates a deterministic 131,597-byte
   file and patches 19 bytes starting at offset 32,761. It reopens and
   compares the file, then AmigaDOS copies it and moves the copy to a
   long name with spaces in another directory. The checker compares both
   files byte for byte, including a read past the expected end.
2. After disk activity stops, power the board off and on. Start a new
   capture as cold.log. Run `Execute SYS:PBTrial/Verify` once.
   This rechecks both files before cleanup. It also opens a copy for
   replacement, deletes the test data and checks that the paths are gone.
   The script then runs six five-job cycles followed by a seventh for
   comparison. Results go to SYS:PBTrial, leaving prior scores in SYS:Bench.
3. Wait for `BENCH pb-end-suite-1` and the prompt. Stop capture and
   copy the PBTrial results to a fresh host directory. Check both logs
   and extract the individual jobs for the normal reporter.

```sh
python3 -B benchmarks/cm5_storage.py memory results/PBTrial > memory.jsonl
python3 -B benchmarks/cm5_storage.py check write.log cold.log batch.log
python3 -B benchmarks/suite.py report batch.log --expect-batch 7 --build cm5-test --results results/PBTrial > runs.csv
```

PBTrial runs each workload in its own synchronous AmigaDOS shell.
The parent retains its signal bits across all seven cycles. Use a newly
generated kit to include both Child and Guard. Guard runs inside Child
and applies the [WP45 cleanup fixes](../docs/Host060.md#wp45--benchmark-resource-cleanup)
to the loaded ADoom, Silkcut, Ocean Machine and Rift builds. Keep the
pinned corpus versions. A mismatched cleanup site fails the launch.
Starstruck runs directly under Child. Existing batch scripts
outside PBTrial still run in the invoking CLI.

The memory command emits one JSON object per job in launch order. Meter
records pre (before Avail FLUSH), clean (after FLUSH) and post (after
return) in separate files such as pre-doom-1.txt. A missing or malformed
sample stops analysis. For an interrupted run, use --cycles N before
memory for N complete cycles. Inspect the raw files for the last partial
cycle. Compare like phases across loops since the meter, output handle
and shell stack affect absolute memory and open counts. The serial
start/end markers exclude all three samples.

The checker requires ordered return markers, nonzero frame activity and
at least 7,200 seconds of samples before the final cycle. For a short
smoke test pass `--cycles 1` before each subcommand and
`--min-seconds 0` after `check`. Adjust `--expect-batch` to match.

Check the serial `[HEALTH]` records for temperature in Celsius, firmware
throttling flags in hex, measured ARM MHz, free kernel heap in bytes,
HDMI audio resyncs and display drops. These are sampled values. Job
completion alone cannot establish picture or audio quality. Run the
standalone floppy and interactive utilities separately.

For a single-boot, seven-cycle Mac Emu68 run with the same five batch
jobs including Rift, see [WP43 and WP44](../docs/Host060.md#wp44--continuous-application-soak).
Use the extracted Bench tree. The Mac runner stages each job on the
guest RAM disk and does not require a CM5 or access to eMMC.

For the cumulative Mac CPU, Workbench and continuous tests see the
[regression runner](../docs/Host060.md#wp48--regression-runner).
The quick level needs no private Amiga software.

### Mac OS compatibility matrix

See [WP49](../docs/Host060.md#wp49--operating-system-compatibility) for
local media preparation, the optional `--os-config` stage, desktop checks,
the known Kickstart 2.04 reset and separate FS-UAE storage tests.

### Stock 68000 CPU and bus timing

The [WP50 Mac harness](../docs/Host000.md) runs without Amiga media.
It is separate from the accelerated Emu68 regression suite.

### Application-only CM5 soak

For a repeat of the application soak after storage qualification, prepare
a fresh PBTrial kit as above. Execute SYS:PBTrial/Soak from a clean boot.
Keep its serial capture separate from the Write and Verify procedure.
The guarded ADoom command supplies the WAD directory explicitly because
PROGDIR: can resolve to the directory containing Guard.

```sh
python3 -B benchmarks/cm5_storage.py soak soak.log batch.log
python3 -B benchmarks/cm5_storage.py memory results/PBTrial > memory.jsonl
python3 -B benchmarks/suite.py report batch.log --expect-batch 7 --build cm5-test --results results/PBTrial > runs.csv
```

The soak command checks application markers, durations and frame activity.
The separate check command still requires the write and cold boot markers.
Inspect the ADoom scores and compare clean memory, signals and library
counts at the same job across cycles. A successful launcher return alone
does not verify the output.

### Additional interactive benchmarks (WP161)

The optional CM5 utility set contains [SysSpeed 2.6](https://aminet.net/package/util/moni/sspeed26),
[xSysInfo 0.12.0](https://github.com/reinauer/xSysInfo/releases/tag/v0.12.0)
and [StoneBench 1.96](https://aminet.net/package/util/moni/StoneBench).
SysSpeed uses [MUI 3.8](https://aminet.net/package/util/libs/mui38usr).
Use the LhA command line extractor and a private directory outside the checkout.

```sh
python3 -B benchmarks/utilities.py --cache "$HOME/utility-cache" --fetch
```

Omit `--fetch` to verify offline. The helper checks the pinned SHA-256 digests
and extracts selected members in memory. Keep the archives, generated trials,
and installed guest software private. See [CM5 instructions](../docs/CM5-Benchmarks.md)
for the interactive test procedure.
