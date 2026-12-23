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
| silk, ocean, star, rift | Silkcut, Ocean Machine, Starstruck, Rift | Guest program returns zero before its timeout |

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
