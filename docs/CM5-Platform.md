# CM5 IO Board platform tests

These options target the accelerated Pi 5 build on the official CM5 IO
Board. All are off by default. The signed development trial preserves the
installed recovery kernel and uses the RAM overlay for guest writes.

## WP131 cooling

`CM5_IO_FAN=ON` uses RP1 PWM1 channel 3 on GPIO45 at 25 kHz with inverted
polarity. GPIO29 remains an input. The RIO output holds the fan at full
speed for the first second to establish fan feedback. The controller
then samples the temperature, throttle flags and rising edges every
five seconds. The same curve runs in recovery, trials and normal builds
with fan control enabled. Cool idle operation commands a full stop.
A hot board can request cooling even while waiting for a job.

| Rising temperature | Duty |
|---|---:|
| Below 60 °C | Off |
| 60 to under 64 °C | 20% |
| 64 to under 66 °C | 30% |
| 66 to under 69 °C | 40% |
| 69 to under 72 °C | 60% |
| 72 to under 75 °C | 80% |
| 75 °C or higher | 100% |

On cooling the running fan drops below 30% under 62 °C and stops
below 55 °C. Both stop and full speed use direct RIO output. A failed
or implausible temperature reading, active throttle flags or fewer than
two tach edges per second when driven selects full speed. A complete
window at zero duty requires no pulses.

The controller requests extended status with argument 200. New fan
kernels return the drive during the measured window (`fan_drive`),
the next command (`fan_duty`) and the fault flag (`fan_fault`).
A zero edge count during the first window of a restart can belong
to the previous off interval. Older controllers retain the original
ten-word response. Older firmware still requires positive fan feedback.

The software cannot recover a disconnected fan or a stalled CPU. Sampling
can miss edges. Check for activity and a response to duty changes, and
avoid interpreting the counter as calibrated RPM.

### WP200 fan check

After the corpus, a separate signed trial on the CM5 IO Board ran
the idle guest. Temporary minimum temperature inputs of 61 and 65 °C
exercised the two low settings without heating the board. Sensor and
throttle checks remained active, and telemetry reported measured
temperature. The fan started from rest at 20%, accelerated at 30%
and stopped again. After startup, typical five-second windows showed
214–246 edges at 20%, 385–418 at 30% and zero at rest. The temporary
stimulus is absent from the recovery build. This validates low-speed
control on the attached fan, not a sustained high-load thermal run.

The installed recovery image has its own fan driver. The signed
Wi-Fi slot only changes trials. To apply this behaviour permanently,
replace the recovery kernel during a later USB maintenance window
using the verification steps in [CM5 deployment](CM5-Deployment.md).
Keep the existing keys, boot selection and trial extent.

## WP132 NVMe data drive

```sh
PI=5 CM5_IO_FAN=ON CM5_NVME=ON bash scripts/build-kernel.sh
```

This keeps firmware boot, Pi4000 configuration, ROMs and FAT files on
their original device. The external PCIe1 root port accepts a directly
connected NVMe controller. RP1 stays on PCIe2. The polled driver uses the
first active namespace and 512-byte or 4096-byte logical blocks without
metadata. Six uncached pages hold two queue pairs and two 4 KiB buffers.
A timeout or invalid completion disables subsequent I/O until reboot.

No partition is exposed automatically. For an existing, dedicated MBR
primary partition of type 0xDA containing a flat Amiga filesystem image,
add a hardfile2 entry to the machine's .uae file. For example, for primary
partition 1, a free DH2 slot, 32 sectors per track, one surface and two
reserved blocks, use

```ini
hardfile2=ro,DH2:nvme0p1,32,1,2,512,-128,,uae2
```

Match the geometry to the actual image. Select nvme0p1 through nvme0p4.
The 0xDA designation is an explicit project convention. The driver checks
bounds and rejects overlapping partitions, extended MBR layouts and GPT.
The guest uses 512-byte sectors and a 32-bit sector count. A missing or
unsuitable partition cannot become a raw whole-disk fallback. This driver
does not convert a PC filesystem into an Amiga disk. Keep unrelated data
off experimental write targets.

The default build rejects writes. A writable build requires both
`CM5_NVME_WRITES=ON` and explicit `rw` in hardfile2. This is experimental.
The lab and read-only builds prohibit that option. Writes request Force
Unit Access. Partial 4 KiB writes use read-modify-write and have no
power-loss atomicity guarantee.

## WP133 physical NVMe integrity

Use only on a lab SSD with **explicitly reserved** 512-byte sectors
4096–6143. Even an all-zero gap can belong to a boot loader or another
tool. Check the layout and ownership independently before authorizing it.
Use dedicated power, the fan and the managed Wi-Fi recovery environment.
The test replaces the signed eMMC trial slot and leaves recovery as default.

```sh
python3 tools/lab/nvme_check.py --host "$CM5" --country GB \
  --sectors "$SSD_SECTORS" --reserved-zero-gap --output wp133-run
```

Supply the expected capacity in 512-byte sectors and a new output directory.
The controller uses the existing private cm5.key and cm5-sign.seed files.
Keep results.json until cleanup is verified. The special +gap1 trial
requires CM5_NVME_CHECK=ON. Guest NVMe access is disabled. The authenticated
commands take a run identifier and cannot specify an address or payload.

1. Reject unsupported media and partition layouts. Check every target byte
   for zero twice, then write a deterministic 1 MiB stream with mixed request
   sizes and Force Unit Access. Read back and compare.
2. Reboot through recovery. Compare every byte again before restoring zeros.
   Check the restored bytes immediately.
3. Reboot through recovery again and verify zero persistence. Return to
   recovery. Check the complete flag in results.json.

The host checks SHA-256 independently. The guard digest covers sectors
0–4095 and 6144–8199, including the MBR. An interruption can leave test
data behind. For an intact pattern, rerun with the same arguments and
`--restore-only`. This mode checks the saved guard and pattern before
clearing anything. If the pattern is partial or the guard differs, stop
and inspect the device. There is no force-erase command.

On the CM5 IO Board with a 1,953,525,168-sector SSD, the Wi-Fi run
passed on three distinct trial boots. The initial scan took 83 ms.
Writing 2,048 sectors and checking the result took 484 ms. The second
boot verified the complete pattern in 85 ms and restored and checked
zeros in 493 ms. The third boot verified zeros in 84 ms. All five
operations returned the same guard digest and no controller errors.
These times include verification and hashing, so they do not measure
sequential disk throughput.

This procedure tests warm reboots. Power removal, physical 4 KiB media
and AmigaDOS writes to a dedicated 0xDA volume require separate tests.

## WP134 video and audio timing

Run from the Mac with a fresh output directory, the paired lab receiver
and signing key, IO board fan and SSD fitted and HDMI disconnected.

```sh
bash scripts/test-cm5-platform.sh
caffeinate -i python3 -B tools/lab/run_cm5.py --platform \\
    --host "$BOARD" --country GB --output work/results/cm5-platform
```

The authenticated platform command has four fixed actions. They report
status, request two full-speed fan windows, or select PAL or NTSC while
BenchBoot is idle. There is no remote sector or register command.
The trial compares 256 pairs of 4 KiB reads near both ends of the
namespace and three guest-sector reads against their containing pages.
No disk content is returned to the controller.

The board tests the production scaler in strips at 1280×720 and 1920×1080,
16 and 32 bits, with red/blue swaps and boundary sentinels. For each of
PAL, NTSC and PAL, the controller verifies both chipset geometry and
crystal selection, captures a non-silent Paula tone and then compares
frame and mixer increments against the board clock over about 25 seconds.
The thresholds are ±0.6 frames/s and ±20 ms of accumulated mixer error.
Inspect report.html, platform.json and results.json.

An active BCM2712 display uses firmware timing. A live F11 change that
needs a new output rate stays pending for Save and restart. In headless
mode the guest can reset into the selected standard immediately. The
Wi-Fi counters and mixer samples establish internal timing. They cannot
establish actual HDMI refresh, scanout quality, dropped frames at the
receiver, or end-to-end A/V offset. To finish that qualification, use
HDMI0 with a receiver, verify the four 720p/1080p and 50/60 Hz modes
and measure a coincident video flash and audio pulse at the receiver.

## Results on the 8 GB wireless CM5 IO Board

Trial eba7d76 loaded over Wi-Fi, returned to recovery without local
intervention and reported no scanout buffer or active HDMI DMA.
No physical HDMI measurements were possible. All three tone captures
contained audio. The board completed all four offscreen scaling cases.

| Guest | Board interval | Frames | Frames/s | Mixer time error |
|---|---:|---:|---:|---:|
| PAL | 25.699 s | 1,283 | 49.9241 | +0.262 ms |
| NTSC | 25.584 s | 1,531 | 59.8421 | −0.213 ms |
| PAL | 25.507 s | 1,273 | 49.9079 | +0.484 ms |

All three windows used a 27,928 Hz mixer. Temperature peaked at 43.875 °C
in the timing windows. Tachometer samples rose from about 620 edges per
five seconds to 1,500 during the boost test, then fell back to about 560.
No controller fault or active throttle flag appeared.

The SSD negotiated PCIe Gen 2 ×1. Namespace 1 reported 1,953,525,168
512-byte sectors. All 256 read pairs and three sector comparisons
matched. The paired reads took 25,388 µs including comparison. This is
a small repeated-read correctness test, unsuitable for estimating
sustained drive performance. The test never issued an SSD write.

The Mac checks exercised the real hardfile2 parser and bmhd.device
request handler with RAM-backed controller completions. They covered
read-only and write-enabled builds, duplicate and missing partitions,
out-of-range requests, 512-byte and 4 KiB media, partial-block writes,
completion wrap, timeout and tag mismatch. Physical partition mounting,
durability and removal remain untested.

A separate Wi-Fi trial with the same revision ran Starstruck in 401.660 s
with automatic cooling and the default eMMC storage path. The 364 board
samples ranged from 38.929 to 51.569 °C. The sampled tachometer count
rose from 584 to 836 edges per five seconds. All throttle flags stayed
clear. The demo returned zero and all eight media pairs verified. Both
trials returned to the existing recovery image with advancing frames.
