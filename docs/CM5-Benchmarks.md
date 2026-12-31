# Unattended CM5 benchmarks over Wi-Fi (WP119–121)

Use a dedicated Pi4000 test board running the [WP118 recovery receiver](CM5-Deployment.md)
and its paired Mac. Keep the fan and a suitable dedicated supply connected,
J2 removed and the CM5 on the trusted test LAN. A DHCP reservation is
recommended. Neither a display nor USB data connection is needed.

## Run a suite

Use a Python 3.10+ environment with PyNaCl and Pillow, the normal
[Pi4000 build tools](CM5.md) and vasmm68k_mot in PATH. Start in the
cm5 checkout. The worker assumes an existing BenchBoot AmigaDOS folder
boot at amiga/hdd/BenchBoot on the second eMMC partition. It must have an
S/Startup-Sequence that executes S:User-Startup, working DOS commands and
the installed [benchmark corpus](../benchmarks/README.md) under SYS:Bench.
The build embeds the small test programs only. Supply your own OS and
media. Replace GB with the local regulatory country and set BOARD to
the actual paired address.

```sh
python3 -m pip install PyNaCl Pillow
python3 tools/lab/run_cm5.py --host "$BOARD" --country GB \
    --output work/results/wifi-01 --jobs speed tone doom silk
```

Use a fresh directory for each run. The default jobs are speed, tone and
doom. Set --repeat to run the selected list again on the same guest for
soak testing. Repetitions share the trial's RAM overlay. For a fresh
guest and overlay, run a new suite. Avoid other controllers and local
input until it finishes. Each suite replaces the previous signed trial.
The controller and signing keys default to ~/.config/pi4000/cm5.key and
~/.config/pi4000/cm5-sign.seed. Override with --key and --signing-key.

The runner builds with CM5_JOBS=ON, the trial role, Wi-Fi, read-only
eMMC, fan, profiling and USB diagnostic support. It checks the receiver,
uploads the signed image, requests a one-shot boot, verifies the new
session and build label, and waits for the guest. A failed job stops
the suite. The runner requests a reboot in cleanup and confirms recovery
with a different session and advancing frames. If the controller loses
contact the [watchdog lease](Remote-Lab.md) still applies. A failed run
or unverified recovery returns a nonzero exit code. An unreachable board
may require local recovery. Never infer a successful boot from silence.

## Jobs and evidence

| Job | Test | Pass condition |
|---|---|---|
| speed | Three guest E-clock samples of five loops | Valid timing report and zero return code |
| tone | Paula channel 0 test signal | Guest activation report, zero return code and non-silent mixer capture |
| doom | ADoom demo3, native 320 × 200, sound effects disabled | Exactly one 2,134-gametic result, positive realtics and recognised return code |
| silk | Silkcut final | Return code zero, at least 300 seconds and 14,500 frames, non-uniform picture and non-silent audio in a capture after 300 seconds |
| ocean, star, rift | Ocean Machine, Starstruck, Rift | Zero return before timeout, at least 60 seconds and 3,000 frames |

ADoom uses its error handler for a successful timedemo, so 20 is accepted
only with the timedemo evidence. Its reported rate is 35 × 2134 / realtics.
Guest milliseconds cover program dispatch through return. They include
startup and exit. Short loops can vary with scheduling. Use the individual
samples as well as the median. Telemetry is sampled between file transfers.
The runner checks for missing temperature, 80 °C or higher, current
throttling flags, missing frame progress and job timeouts. This is a
software check, not an independent hardware thermal cutoff.

Inspect report.html offline for embedded images, audio, guest text and
temperature traces. report.md links to source artifacts. results.json
records build identity, upload time, health and outcomes. Each job keeps
its guest output, result.json, telemetry.jsonl, raw PPM, line-doubled PNG
and mixer WAV. The first sample is taken about eight seconds into a long job,
then after 25 more seconds and every minute thereafter. The tone is sampled
early and very short tasks are captured after completion. Each capture
fetches 24,000 stereo frames followed by a framebuffer. They are independent
samples, not a synchronised recording. Loading screens and silence are
possible. A demo return alone cannot verify visuals or audio sync. Do not
publish private captures, guest data or machine-specific logs.

## WP122 extended soak

Use the paired receiver, dedicated power and connected IO board fan.
Keep the host awake and the controller session exclusive. On macOS run

```sh
caffeinate -i python3 -B tools/lab/run_cm5.py --host "$BOARD" --country GB \
    --output work/results/soak-01 --soak
python3 -B tools/lab/soak.py work/results/soak-01
```

The first command builds and signs a jobs2 trial. It runs the entire
AmigaDOS batch in order on one guest with the same RAM overlay. After at
least six complete passes and 7,200 seconds on the board clock it runs
one further comparison pass. Additional full batches fill any shortfall.
Do not combine --soak with --jobs or --repeat. The standalone floppy
State of the Art and interactive SysInfo and AIBB use separate workflows.

The guest sends three snapshots via the trial-only $de7ff8 register.
Each records free and largest Chip and Fast blocks, the parent's allocated
Exec signal mask and the asl.library open count. Samples bracket a
C:Avail FLUSH request and follow job completion. Guest timing includes
this housekeeping. Counts refer to the parent shell and system library
list. They cannot prove absence of transient allocations or leaks inside
a demo.

The runner audits the results after recovery. The second command repeats
that audit offline and regenerates soak.csv. It checks order, board time,
guest reports, final telemetry, current thermal flags, sampled fan activity,
stable parent signal allocation and zero ASL opens. It checks raw PCM and
RGB hashes and the doubled PNGs. Each demo needs at least two different
nonuniform pictures, some nonzero PCM and at least 90% of its first run's
duration. ADoom is deliberately silent. Compare like-for-like memory
columns after warm-up. A shorter first run, intermittent artefacts or
subtle audio drift still need independent review.

## Manual operation on an existing benchmark trial

```sh
KEY="$HOME/.config/pi4000/cm5.key"
python3 tools/lab/bench.py --host "$BOARD" --key "$KEY" status
python3 tools/lab/bench.py --host "$BOARD" --key "$KEY" run speed work/speed-01
python3 tools/lab/bench.py --host "$BOARD" --key "$KEY" start sysinfo
```

Start queues one job. The interactive SysInfo and AIBB launchers need
manual input and are excluded from unattended suites. The existing
[controller](Remote-Lab.md) can supply input and capture evidence. Issue
authenticated commands more often than every 90 seconds to maintain
the trial, or reboot back to recovery. The floppy-based State of the Art
is outside this AmigaDOS worker.

## Implementation and host checks

The worker stages its programs and temporary startup in a bounded 512 KiB
copy-on-write overlay. When full it rejects new sectors. The physical
storage write guard stays enabled. The opt-in mailbox at 0xde7ffc is
visible only in the benchmark trial. Guest reads claim the pending numeric
job. A completion write returns the DOS result. Packet opcode 10 queries
or queues a job. Only the fixed job table is accepted. Existing session,
authentication, sequence and retransmission checks still apply. The guest
is trusted test software and can produce its own reports.

```sh
python3 -B tools/lab/test_jobs.py
python3 -B tools/lab/test_deploy.py
bash scripts/test-cm5-network.sh
```

## CM5 qualification

The one-command run on the official CM5 IO Board used an 8 GiB wireless
CM5, 32 GB eMMC, NVMe, fan and dedicated power. No USB data link, HDMI
monitor or manual reboot was used. The WP118 receiver verified the
5,816,352-byte trial in 33.9 seconds. Trial f9a214e completed speed, tone,
doom and silk in sequence. ADoom reported 1,538 realtics (48.56 fps) in
both the preliminary and automated runs. Silkcut returned zero after
170.532 seconds in the automated run. Its first sample was silent during
loading and three later samples contained audio. Peak sampled temperature
was 42.226 °C. Recovery returned to the paired address with advancing
frames. The eight captured RGB/PCM pairs matched their stored hashes.

Ocean Machine, Starstruck, Rift, SysInfo and AIBB were not exercised in
this qualification. Long repeated suites and hardware fault injection
remain separate checks.

### WP122 hardware results

**Correction from WP159.** The old return-code and duration checks accepted
truncated Silkcut runs. The 165–171 second results here and above remain
useful for process and memory checks only. They fail the current playback
criteria. Allow about three extra minutes per complete batch.

On the same CM5 IO board, trial d2847a6+jobs2 ran headless with the fan,
dedicated supply and NVMe attached. Upload took 32.19 seconds. Six batches
occupied 7,854.126 seconds on the board clock. The seventh finished at
9,158.542 seconds from the start of the first batch. All 35 jobs passed.
The paired recovery service returned with a new session and advancing
frames. The recorded results were audited offline with soak.py.

| Cycle | ADoom fps | Silkcut s | Ocean Machine s | Starstruck s | Rift s | Peak °C |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 48.56 | 170.552 | 374.657 | 398.935 | 321.653 | 44.974 |
| 2 | 48.63 | 164.923 | 370.471 | 396.171 | 321.633 | 44.974 |
| 3 | 48.59 | 164.943 | 370.511 | 396.172 | 321.653 | 44.974 |
| 4 | 48.63 | 164.963 | 370.511 | 396.212 | 321.633 | 44.974 |
| 5 | 48.63 | 164.964 | 370.530 | 396.211 | 321.632 | 45.523 |
| 6 | 48.63 | 164.964 | 370.511 | 396.191 | 321.653 | 45.523 |
| 7 | 48.63 | 164.963 | 370.531 | 396.191 | 321.633 | 46.073 |

Cycle-five Rift and the following two ADoom launches completed normally.
All 105 memory snapshots had 16 free parent signals and zero asl.library
opens. From job two onward every post-FLUSH reading showed 1,964,584
Chip and 1,675,194,656 Fast bytes free. The largest blocks remained
1,774,232 and 863,492,736 bytes respectively. These results cover the
isolated shell and guarded launchers on the RAM overlay.

All 8,705 telemetry readings had zero throttle flags and positive fan
feedback. The longest interval between board samples was 7.512 seconds.
All 185 capture pairs verified, with nonzero PCM in 143. Every demo
launch produced varying images and nonzero audio. The headless samples
do not measure physical HDMI output, continuous synchronisation or
frame-perfect rendering. This test does not exercise persistent writes.

### WP135 thermal checks

Use the standard run_cm5.py arguments with `--thermal-short` for three
complete batches (about 65 minutes). The audit requires at least an hour
on the board clock. `--thermal` instead waits for four hours of complete
batches and adds a final regression. Both modes enable automatic fan
control and require an attached NVMe SSD with no guest NVMe volume.

Each telemetry poll compares 16 pairs of 4 KiB reads from a rotating
2 MiB prefix. Only counts and status leave the board. A stalled count,
mismatched reads, lost fan feedback, throttle flags or temperature of
80 °C stops the run. The audit checks PWM and paired-read progress
alongside the WP122 memory, media and completion checks. This load
does not measure sustained SSD throughput.

On the wireless CM5 with dedicated power and the SSD attached, three
batches completed in 3,943.505 s. The original extended controller was
stopped before issuing job 16 when the test window was shortened. The
separate three-batch audit passed all 15 jobs, 80 capture pairs and
3,650 thermal polls. The SSD passed 58,400 paired reads during the run
plus 256 startup pairs. PWM varied from 45% to 60%, the temperature
peaked at 52.668 °C and no throttle flags appeared. ADoom demo3 reported
48.53, 48.63 and 48.63 fps. The board returned to recovery. The
four-hour qualification remains open.

## Single-pass 68060 Hybrid regression (WP158)

Start from recovery with a fan and the BenchBoot volume described above.
Set `P4_LIBS` to a local folder containing the standard MMULib
`68060.library` and `mmu.library`. Set `STATE_ADF` to the prepared
`state.adf` from the corpus. Use fresh output directories for both commands.

```sh
caffeinate -i python3 -B tools/lab/state_demo.py --host "$BOARD" --country GB \
    --adf "$STATE_ADF" --output work/results/hybrid-floppy
caffeinate -i python3 -B tools/lab/run_cm5.py --host "$BOARD" --country GB \
    --hybrid --interactive --repeat 1 --output work/results/hybrid-dos
```

The first trial boots a hash-checked, write-protected DF0 disk with no
guest hard disks. Review the sampled screens for the final SKID ROW card.
The observation window starts after Wi-Fi connects. Silence on the final
card is expected. The second trial checks the CPU identity and disabled
translation, runs the compatibility probes, Speed and Tone, then runs
ADoom, Silkcut, Ocean Machine, Starstruck and Rift on one guest. It
leaves demo3 intact and refuses the short CPU profiling job. Speed uses
three samples in a single invocation. Interactive trials finish with
a CPU counter check.

For an unattended compatibility pass, omit `--interactive` and use
`--hybrid --repeat 1` with the default five jobs. The runner repeats
the guest CPU probes in `post-app` before checking the closing counters.
After recovery it rechecks the two sets of Hybrid probes, CPU
counters, Speed timings and Tone audio from the saved evidence.
It also verifies the five jobs against guest reports, frame
counts, telemetry, memory snapshots and captured media, writing
`batch.csv`. To recheck saved job evidence offline, run

```sh
python3 -B tools/lab/soak.py --single --controls work/results/hybrid-dos
```

The WP200 `--controls` option requires an unattended pass with both
probe reports. Omit it for older results without closing probes.
The five jobs and recorded recovery are checked either way.
To compare a single
pass with a known complete run of the same corpus, add a reference.

```sh
python3 -B tools/lab/soak.py --single --controls work/results/hybrid-dos --reference work/results/previous
```

The verifier rechecks the five jobs in both directories and the controls
in the current directory. It
leaves the reference untouched and adds the reference duration and
signed difference in seconds to the new batch CSV. A demo returning
in less than 90% of its previous duration fails the same check used
by repeated soak cycles. ADoom uses its timedemo result instead,
since a faster run can legitimately finish sooner.

To check the separate floppy trial, run

```sh
python3 -B tools/lab/soak.py --state work/results/hybrid-floppy
```

The floppy verifier checks the observation window, board health,
frame progress, saved pictures and audio, and compares the final RGB
image with the reviewed WP179 SKID ROW card. Review the intermediate
frames for drawing errors. Running the verifier without either switch
retains the full soak duration and cycle requirements.

With `--interactive`, wait for each application to start. The controller
captures a screen automatically and after each command. Use `snap`,
`move X Y` (relative mouse counts), `click X Y [button]` (1 left, 2 right)
or `key N` (Amiga raw key number). Inspect the numbered PNGs for the pointer,
select a test, wait for completion, capture the score and quit through the
application. Each application has a 15-minute limit. EOF or `stop` aborts
the trial. A clean exit confirms program return only. Review scores manually.

AIBB uses its own `-c0 -f0 -m0` compatibility options to avoid the 040
PTEST probe. These switches apply only to AIBB. SysInfo runs normally.
Keep local trial images private as they include supplied media or libraries.
Both commands replace the signed trial slot and request a return to recovery.

AIBB 6.5 can release the CLI immediately and open behind Workbench.
Click the Workbench screen depth gadget at top right to bring it forward.
Dismiss the preferences notice, run Dhrystone once and capture the result.
After reviewing it, send the screen behind Workbench or quit and enter
`done` at the controller prompt for a detached program. In SysInfo, press
Speed once and wait until the comparison bars and figures replace
Computing Speed. Enter `snap` before clicking Quit. To run only the GUI
tools, replace `--hybrid --interactive --repeat 1` with
`--apps-only aibb sysinfo`. This skips the probes and batch.

### WP158 hardware results

One fan-cooled CM5 pass over Wi-Fi, based on 3944ebf. The DF0 trial
reached the final SKID ROW card. The DOS trial identified a 68060 with
integrated FPU, TC $00000210, translation off, 68060.library 47.2 and
mmu.library 47.12. All 12 checks returned zero. Speed medians in ms were
0.4956 integer, 2.7471 branch, 0.1947 FP, 0.4012 mixed and 0.3400 register.
Tone produced a nonzero PCM peak.

| Program | Guest seconds including startup | Result |
|---|---:|---|
| ADoom | 49.704 | 2,134 gametics in 1,539 realtics, 48.53 fps |
| Silkcut | 355.928 | Returned 0 |
| Ocean Machine | 374.918 | Returned 0 |
| Starstruck | 398.195 | Returned 0 |
| Rift | 322.876 | Returned 0 |

Peak sampled temperature was 55.4°C. All four demos returned with the
same free Chip and Fast counts (1,964,584 and 1,675,078,328 bytes),
16 free parent signals and zero ASL opens. Silkcut took 2.09 times the
WP122 first-pass duration. This is a historical comparison across builds.
See the WP159 correction below. Single-pass sampling cannot establish long-term
stability or frame-perfect audiovisual playback.

The first controller stopped after Rift when AIBB released its CLI.
The GUI-only trial handled the detached application. AIBB's 68000 code
measured 1,527,183.87 Dhrystones/s. AIBB stayed idle behind Workbench
during SysInfo 4.4 Speed. SysInfo reported 2,707,140 Dhrystones, 2,825 MIPS
and 5.91 MFLOPS. Its ratios were 148× A4000/040 and 2,224× A1200.
SysInfo flagged “Questionable! JIT?” so treat these as synthetic scores.

### WP159 — Silkcut completion and timing correction

The 171-second 68040 reference ended early with a successful AmigaDOS
return. Both modes showed the train around 94 seconds and the dancer
around 154 seconds. The unrestricted 040 returned near the mountain
transition. The Hybrid continued through the later scenes.
[Earlier reports on Pouët](https://www.pouet.net/prod.php?which=12034)
suggested testing sensitivity to CPU speed around this transition.

| CM5 Wi-Fi trial based on 6924149 | Guest seconds | PAL frames/s | Sampled peak °C | Playback |
|---|---:|---:|---:|---|
| 68040 full speed | 171.233 | 49.918 | 47.7 | Early return |
| 68040 with 55 million guest instructions/s ceiling | 359.994 | 49.920 | 49.9 | Passed |
| 68060 Hybrid full speed | 355.927 | 49.920 | 53.2 | Passed |

Both successful trials showed the mountains at 180 seconds and had
nonblank frames and active audio past 300 seconds. The separate Hybrid
profiling run took 355.908 seconds. The 12 Hybrid CPU checks passed.
The 4.067-second difference between completed runs includes loading
and teardown. Display cadence measures PAL output, not unique 3D frames.
A music-timed demo is unsuitable for inferring general CPU throughput.

Only the 040 lab worker applies the existing speed governor while job 4
runs. A slower setting stays in effect. Return or reset restores the
previous setting. For manual playback on an unrestricted 040, select
the 68060 75 MHz speed preset for this demo. This is a timing workaround.
The exact reason the demo exits early is unknown. Hybrid arithmetic,
exception handling, CPU speed and the installed demo files are unchanged.

Reproduce with the normal Wi-Fi suite command and `--jobs silk`, then
use a fresh directory and `--hybrid --jobs silk` with P4_LIBS set.

## Headless visual, floating-point and input regression (WP202–204)

Use the paired Wi-Fi lab, a dedicated supply and the same private
BenchBoot volume and P4_LIBS as for the Hybrid corpus. Leave physical
inputs idle. Each command boots a signed read-only guest trial, runs
the normal Hybrid probes and two extra guest programs, then checks the
closing CPU counters and recovery. Ordinary corpus runs omit the new
programs and scene buffer.

```sh
python3 -B tools/lab/run_cm5.py --host "$BOARD" --country GB --regression \
  --output work/results/doors
python3 -B tools/lab/run_cm5.py --host "$BOARD" --country GB --regression \
  --jobs speed --output work/results/grids
```

### WP202 visual comparisons

The default regression plays Silkcut to completion. In a CM5_SCENES
trial, PICTURE 205 arms one bounded recording, with the first guest frame
number and SCN1 marker in the response. Starting 2,000 frames after the
request, the board samples the green channel in the original guest crop
every 15 frames. Seven 800×240 sheets hold 140 thumbnails of 160×60 pixels.
PICTURE 206 selects a complete sheet by zero-based index for normal FETCH.
The recording uses 1,344,000 bytes of RAM. Wi-Fi download happens after
the demo. These samples cover roughly seconds 40–82 at PAL speed. They
precede scaling and HDMI scanout.

Keep reviewed clean and defective recordings locally. Each needs files
00.png through 06.png. Use matching crop and timing. The optional
`--doors "$CLEAN" "$BROKEN"` on the first command requires a visual match.
Without references, a successful run certifies capture and guest execution
only. To recheck saved evidence on the Mac:

```sh
python3 -B tools/lab/visual.py "$CLEAN" work/results/doors/scenes --broken "$BROKEN"
python3 -B tools/lab/visual.py "$OLD/002-silk" "$NEW/002-silk" --window 8
python3 -B tools/lab/visual.py "$OLD_FLOPPY" "$NEW_FLOPPY" --window 10
python3 -B tools/lab/visual.py "$OLD_MARTINI" "$NEW_MARTINI" --window 2
```

The door check aligns the opposite wall with a single offset over the
approach, measures the left panel over three frames and checks motion.
A closer match to the faulty panel or a large residual accompanied
by lost wall texture is a regression signal. Uncertain
alignment, missing movement or ambiguous scores require review. This
is a detector for the known diagonal smear, not a general 3D oracle.

For other TBL demos, give the two job directories as in the Silkcut
example. For State of the Art use the two state_demo.py output folders.
The window is in seconds, or snapshot indices for screen-NNN.png.
Exact checks compare decoded RGB. A close match needs mean absolute
error at most 10/255 and no tile above 32/255 on a 96×64 reduction.
The tool preserves sample order. Missing or divergent images return
nonzero for manual review. Sparse frame timing can produce false alarms.
Continue to use soak.py --state for the exact final card and audio check.

The speed variant automatically verifies three replays per Mandelbrot
grid at zoom 0 and 20 with orbit.py. It checks update counts, escapes and
iteration hashes before colour conversion. It does not measure the full
RetroBench32 application or validate its palette.

### WP203 FP and WP204 input

CheckFCMP tests all 32 FBcc conditions on 512 reproducible operand pairs.
It checks the condition nibble, branch bitmap and integer increments
across FMOVE, FCMP and FBcc. Its Python oracle includes signed zeros,
infinities, quiet NaN, subnormals and adjacent doubles. Exceptions are
masked in the guest probe. The Mac suite separately exercises extended
operand fallback and exception delivery. For a nonzero CheckFCMP result,
the high bits (RC shifted right nine) select condition, branch or integer
failure (11, 12 or 13), and the pair index is 511 minus the low nine bits.

CheckInput reads the Shift bit through keyboard.device, both mouse
axes, mouse buttons, joystick quadrature, fire and release through
JOY0DAT, JOY1DAT, POTGOR and CIA-A. RC 20 means setup failed. RC 21–26
identifies the next expected step (neutral, right, left, up, down, neutral).
The Mac checks the applied event count and pending queue. This exercises
virtual input downstream of USB. Physical USB enumeration, HID reports,
multi-button pad protocols and disconnects require separate testing.

```sh
bash scripts/test-m68060.sh
python3 -B tools/lab/test_protocol.py
python3 -B tools/lab/test_regression.py
```

### WP202–204 validation on Apple silicon and the headless CM5

The native JIT suite compared 16,384 FMOVE/FCMP/FBcc exits per Hybrid
mode with the software 060 model, including seeded ADDQ/SUBQ gaps.
Strict and relaxed runs passed. The guest independently passed the
512 × 32 branch checks and the keyboard, mouse and joystick sequence.
Both fixed pixel grids matched all three times on the CM5.

| Zoom | Updates | Escapes | Iteration hash | Median grid time |
|---|---:|---:|---|---:|
| 0 | 1,003,246 | 48,053 | 292108b4 | 9.435 ms |
| 20 | 2,739,500 | 10,418 | 79eaa72f | 19.061 ms |

Silkcut returned zero after 355.807 seconds. The 140 timed thumbnails
revealed a polygon over the left wall at the door transition. The first
comparison correctly withheld a pass but needed human review. The detector
now flags a large panel error when contrast drops below 75% of the clean
reference minimum. This rule was calibrated on those captures. The
original faulty template alone missed the lighter polygon.

The following short Wi-Fi trials stopped after capturing the opening.
The values are mean absolute errors in the panel region against the same
reviewed reference, in 8-bit green levels. They are diagnostic, not a
ranking of image quality.

| Trial | Panel error | Minimum contrast | Visual outcome |
|---|---:|---:|---|
| Software register FCMP after probes | 17.88 | 17.40 | Defect |
| Accelerated register FCMP after probes | 19.30 | 17.93 | Defect |
| Same acceleration, fresh guest | 18.45 | 17.44 | Defect |
| Standard corpus files without added probes | 17.59 | 17.07 | Defect |
| Strict Hybrid, fresh guest | 20.51 | 7.29 | Defect |
| Instrumented guest entry | 16.82 | 17.44 | Defect |

The diagnostic launcher reported the same guest entry address `$081041b8`
as the previously clean capture. Entry address alone does not predict the
outcome. All trials returned to recovery. The rendering issue remains open.

Prior paired CM5 recordings of Ocean Machine, Starstruck, Rift,
State of the Art and The Martini Effect exercised the Mac comparator.
They were not new hardware runs. Sparse samples often land on different
poses. A review flag is not proof of a rendering defect.
