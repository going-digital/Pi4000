# Pi4000 benchmark suite

Use a dedicated test system. This suite downloads pinned releases into
ignored local storage, stages AmigaDOS launch scripts and converts marked
Pi4000 performance logs to CSV. It never writes a card, flashes a board or
changes the source Workbench installation. The guest executes third-party
programs with access to mounted Amiga volumes. Disconnect valuable volumes
and use expendable copies. Keep all downloaded software local.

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
