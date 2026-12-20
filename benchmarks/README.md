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

## Workloads

The batch runs ADoom, Silkcut, Ocean Machine, Starstruck and Rift in
that order, three rounds by default. Change this with `--repeat 1` to
`--repeat 9`. To launch one workload, use `--system ... --job doom` or
run `Execute SYS:Bench/run-doom` manually, substituting any ID below
except state. A command returning WARN or worse emits a failure marker.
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
