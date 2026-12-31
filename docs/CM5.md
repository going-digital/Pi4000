# Pi4000 on the Raspberry Pi Compute Module 5 (first pass)

For stock 68000 tests see [OCS/ECS qualification on Mac and CM5](StockCM5.md).

This branch adds an experimental BCM2712 kernel, `kernel-pi5.img`, built with
`PI=5 scripts/build-kernel.sh`. config.txt loads it from a `[pi5]` section, so
the same card works on a CM5, a Pi 5 or a Pi 500.

Status: **Experimental.** The RAM test on an 8 GiB CM5 with 32 GB eMMC
verified sector reads, persistent file writes and the USB serial console. Standalone eMMC boot
reached Workbench on the official IO Board. Full kernel testing
also verified CPU startup, profiler output and HDMI0 stereo playback on
BCM2712 D0. [Wi-Fi and SMB](CM5-NETWORK.md) are opt-in. Headless Wi-Fi and the
[remote controller](Remote-Lab.md) have run on the CM5. SMB still needs
hardware qualification. Bluetooth, Ethernet and RTG remain unavailable.

See [CM5 performance experiments](CM5-PERFORMANCE.md) for optional profiling, JIT and framebuffer builds.

## What it is made of

| Part | Source | Notes |
|---|---|---|
| BCM2712 boot: 40-bit PA MMU, early maps of SoC/RP1/uncached window, Aff1 core numbers, EL1 secondary entry, GIC-400 routing, `/memory` carve below 2 GB | upstream Emu68 BCM2712 port (michalsc/Emu68 PR 359, captain-amygdala) | Taken as is, except: PiStorm/Efinix parts left out; the Pi 5 board's RP1 Ethernet-PHY reset and Wi-Fi power-up are compiled out (`PI4000_BCM2712_RP1`, `PI4000_BCM2712_WIFI`). TCR and the secondary entry change only under `BCM2712`, so Pi 3/4 kernels keep their own. |
| Secondary cores | Pi4000 | All three are woken by PSCI `CPU_ON` (upstream woke only CPU 2): core 0 JIT, core 1 USB, core 2 I/O, core 3 AGA chipset, as on the Pi 4. |
| Console | Pi4000 | BCM2712 debug UART (uart10), not the PiStorm bit-banged GPIO serial. |
| Mailbox | Pi4000 | Same locked property path; request page in the uncached window at PA 0x3E01F000 (low memory holds the trusted firmware), VPU address via the 0xC0000000 alias. |
| Picture | Pi4000 `aga_hvs.c` | `hvs_gen 0`: a firmware framebuffer at the reported display size through 1920×1080. The renderer converts AGA pixels to RGB565 or 32-bit output using the existing crop and fit settings. The BCM2712 HVS (VideoCore VII) is not driven yet; every Pi 4 HVS/PixelValve access lands in a RAM shadow block. No OSD plane (F11 menu may not show) and no RTG hand-over. |
| USB input | Pi4000 xHCI and TinyUSB | The official IO Board's two USB-A ports use RP1 xHCI over PCIe2. The CM4-compatible USB 2 pins (103/105) use BCM2712 DWC2 at PA 0x10_0048_0000 for either host devices or the diagnostic console. |
| SD controller | Pi4000 `bm_sd_emmc2.h` | The BCM2712 sdio1 is a standard SDHCI too, at 0xf2fff000; the firmware has already set up its pins. SD and sector-addressed eMMC share the PIO transfer path. See below. |
| Reboot / power off | Pi4000 | BCM2712 PM watchdog at 0xf2100000. |
| Switched off on BCM2712 | Pi4000 | V3D effects, Bluetooth and the Pi 3 PWM jack. Wi-Fi and SMB default to off. |

## Bring-up checklist

1. Debug UART (115200): `[BOOT] Early BCM2712 ...`, then
   `[BOOT] Waking CPU n via PSCI_CPU_ON` for n = 1, 2, 3 with rc=0.
2. `[BOOT] BCM2712 DWC2 USB mapped`, then `[FRF-NATIVE-USB] firmware power rc=0`
   for the USB-C host. For USB-A check the two RP1 host messages below.
3. `[AGA] HVS: BCM2712 framebuffer WxH depth=...` and the Amiga picture on HDMI.
4. SD: Kickstart from `amiga/rom` found, ADFs listed.

## Hardware observations

A USB RAM boot on the official CM5 IO board identified a BJTD4R with
61,071,360 sectors. Single and eight-sector reads agreed with Linux.
The full read-only kernel reached Kickstart from the supplied RAM image
and produced live counters on macOS. The installed Linux partition was
not a Pi4000 data volume. The early logo uses the permanent uncached mapping
to avoid a fault writing the physical framebuffer address at 0x3f800000.

### HDMI handoff and verification

The AGA renderer claims the firmware framebuffer after the boot splash
has stopped drawing. On this CM5 the firmware echoed the requested
1280×720 resolution and 32-bit depth but returned a pitch of 3840 bytes
and a 4,147,200-byte allocation. Those values describe the original
1920×1080 RGB565 display. Use the detected display dimensions and
validate row and allocation sizes. A failed 32-bit attempt followed
by a valid 16-bit allocation is expected on this hardware.

For a CM5 lab kernel with display telemetry, run this twice on an idle
controller. In an active test script use `c.display()` on its existing session.

```sh
python3 tools/lab/controller.py --key "$KEY" --host "$BOARD" display
```

* `firmware` is the size reported before framebuffer allocation. A zero
  mode means Pi4000 has no usable firmware display. Check the cable,
  monitor input and power before boot. A remote screenshot can still work.
* `edid_header` reports the initial EDID header check. Null means the
  check was skipped. This flag does not validate every EDID block.
* `framebuffer`, `depth`, and `pitch` describe the validated allocation.
  The renderer retries a failed allocation after 25 and 50 more presents.
  A rising `frames_copied` counts completed writes, without establishing
  that a monitor is receiving a signal.
* Older lab kernels lack this query. The ordinary status format is unchanged.

With CM5_PERF enabled, inspect the USB or UART log for the following.

* The final framebuffer line should show valid depth and pitch. A 1080p
  PAL Kickstart test produced a centred 1570×1080 plane at x=175.
* The first, 50th and 250th frame records sample the actual output memory.
  Compare their hashes during animation. A static picture may repeat.
* Run `scripts/cm5-report.py` on steady-state samples. The hardware run
  averaged 49.90 copies per second and 4.90 ms per copy over 41 seconds.
  This measures software presentation. It does not measure the HDMI
  refresh rate, tearing or the monitor's internal conversion.

The physical monitor showed the centred Kickstart screen with correct
colours. This was a read-only USB RAM boot using the default scaler.
Use a 720p or 1080p monitor mode. Higher resolutions are unsupported.

### Auto integer scaling

Select **Display → Scale → Auto integer** or set `bm_scale=8` in the active
machine profile. This CM5 option leaves existing scale choices unchanged.
It follows the Amiga display window instead of the fixed Size crop.
Keep TV borders at zero to use the full monitor.

The scaler centres the largest integer multiple that fits. A 320×200
picture reaches 1600×1000 at 5× on a 1080p monitor. Odd factors require
identical horizontal pixel pairs throughout a progressive image. Real
hires detail immediately restores an even factor for at least 24 more
frames. On a 1920×1080 monitor a 320×180 lores picture fills the
screen at 6×, and a 640×256
hires desktop occupies 1280×1024. Woven fields keep both rows. When even
the base size exceeds the available area the regular fit is used.
HDMI timing stays fixed throughout.

The window must be stable for four frames. For progressive pictures
with black letterboxing, the scaler also tests a centred 16:9 area.
After 30 consecutive frames with picture detail near both inner edges
it removes the bars. Visible pixels in either bar restore the full
height. Dark fades retain the last wide
view. A scene with deliberately black margins can trigger this heuristic.
Select the original Integer mode for fixed framing with a manual crop.

#### CM5 Wi-Fi trials at 1080p

Signed read-only trials of 0c8af3f forced scale 8 with 68060 Hybrid and
reported the selected output rectangle before HDMI scanout. Times include
loading and are measured at the controller. Sampling can miss short changes.

| Workload | Observed output during playback | Completion |
| --- | --- | --- |
| Silkcut | 1600×1000 | Returned 0 in 356.7 s |
| Ocean Machine | 1600×1000, no repeated zoom in the intro | Returned 0 in 374.8 s |
| Starstruck | 1600×1000 | Returned 0 in 400.7 s |
| Rift | 1600×1000 and 1600×950 | Returned 0 in 320.3 s |
| State of the Art | Mainly 1056×852, with other overscan windows | Final SKID ROW card captured |
| The Martini Effect | 1280×1024 loader, 1920×1080 from about 33 s until exit | Returned 0 in 339.1 s |

### Silkcut opening doors on 68060 Hybrid

Check the [sepia clock sequence](https://www.youtube.com/watch?v=HwXNUFSrJ6g&t=70s)
during the Kalms and Rubber credits. The panels stay vertical until the
camera approaches, then separate horizontally. Look for a diagonal smear
from the left panel across the wall. A successful exit misses this fault.

The CM5 reproduced the smear before scaling in both strict and relaxed
Hybrid. Both door transforms and the four original projected corners
agreed at matching poses. Bypassing direct register FCMP fixed the
relaxed Hybrid capture. Reading FPSR instead of forwarding ARM flags
and ending the block just after FCMP each still produced the smear.
The specific code generation defect remains open.

The dispatcher Wi-Fi trial sampled the guest image every 15 PAL frames
through the opening. The panels separated cleanly and the camera passed
through. On the Mac, all 81 sampled frames matched the clean hosted run.
The native tests exercise 147 additional comparison and branch cases
across the restart boundary. The 68040 control previously showed a
different dark polygon and remains unverified.

#### Register comparisons at block entry

Hybrid now starts a translated block **before** register FCMP by default.
Set `CM5_JIT_REGISTER_FCMP=OFF` to restore the checked dispatcher.
A preceding instruction such as FMOVE must commit its result and
status first. The next translation checks both operand shadows and
classes and emits FCMP with its following branch. Immediate comparisons
keep their existing path.

The older accelerated build reproduced the visual defect even though all
8,192 recorded register comparisons gave the expected N and Z bits for
the recorded operands. All 65 pairs of visibility operands at animation
time 688.5 matched the hosted run. This rules out a simple sign error in
those samples. It does not establish that all inputs or exits are correct.

The Apple silicon native suite exercises both paths, including FMOVE to
FP3 before comparing FP1 against FP3, ties, signed zero and both branch
directions. The hosted AmigaDOS harness independently checks the guest
through the software CPU path. Its clock is synthetic.

The extended-precision regression places FP1 one significand bit above
1.0 while FP3 holds exactly 1.0. The binary64 copies tie. The checked
path must resume at FCMP without repeating FMOVE and fall through FBOLE.

The new boundary passed two headless CM5 captures of the doors, one
with the option explicitly enabled and one using the build default.
The earlier faulty binary also passed a headless replay. The recorded
guest entry address changed from `$081041a8` to `$081041b8`.
Shortening the test launcher by 16 bytes left the latter address
unchanged and both implementations again passed. These headless checks
cannot establish the cause of the original failure. WP202 subsequently caught a flat polygon across the left
wall **without HDMI**. It appeared with register FCMP enabled and disabled,
and on a fresh guest before the probes ran. The two original clean captures
therefore establish neither a cure nor a requirement for a physical display.
Keep the accelerated default while investigating the shared rendering path.
See [the headless comparison procedure](CM5-Benchmarks.md#headless-visual-floating-point-and-input-regression-wp202204).

#### CM5 Wi-Fi comparison

One headless RetroBench32 1.22 Processor and Memory run per configuration
on the same CM5, with relaxed Hybrid, read-only guest storage and exit
chaining disabled. Both trials returned to recovery without throttling.

| Measurement | Dispatcher | Block-entry FCMP |
|---|---:|---:|
| Dhrystones | 3,102,330 | 3,103,789 |
| MIPS | 3,238.34 | 3,239.86 |
| MFLOPS | 2,927.45 | 2,926.90 |
| FPU Mandelbrot (fps) | 57.08 | 57.09 |
| Peak temperature (°C) | 63.1 | 64.8 |

These differences do not establish an overall speed change. The
Mandelbrot inner loop uses an immediate comparison, already accelerated
in both builds. The earlier Mac register comparison and branch test
measured 28.45 ns with a software restart and 13.57 ns at block entry
(medians of seven samples, including harness overhead).

## Known risks

- In USB host mode the DWC2's power domain and PHY are assumed to come up from the same
  mailbox call as on the Pi 3. Core 1 must reach the USB service loop for RP1 polling.
- Copy time depends on zoom, output size and depth. Repeat the display
  check on a busy AGA workload before drawing performance conclusions.
- The upstream BCM2712 boot code itself is unmerged and was written for
  PiStorm on a Pi 5.

## TheA1200plus rev 0.6 case LEDs

Build the carrier-specific kernel with `THEA1200PLUS_LEDS=ON PI=5 scripts/build-kernel.sh`.
Copy `work/build/Emu68-pi5.img` to the boot partition as `kernel-pi5.img`.
Generic builds leave these pins untouched. Only use the LED build on a carrier
with GPIO23–25 reserved for these outputs. Both JP3 positions use high for on.
Verify the original cable wiring and polarity before connecting J15.

| LED | GPIO | Guest signal |
| --- | --- | --- |
| H.Disk (red) | 23 | bmhd.device block and folder requests, held for 100 ms after completion |
| F. Disk (yellow) | 24 | Any connected virtual floppy motor latched on, including while deselected |
| Power (green) | 25 | CIA-A PA1 (/LED) driven low gives full brightness. High or input gives 25% duty at 250 Hz. |

Power follows the virtual CIA even when audio filtering is disabled. The PWM
uses host time. Its duty cycle is a starting point for the original LED and
software timing may vary under load. Check brightness, flicker and frame
pacing on hardware. The outputs revert to Power only when the chipset parks.

Run `scripts/test-case-leds.sh` for host checks. On hardware, check the boot
log for `TheA1200plus case LEDs: GPIO23-25`, toggle the Amiga filter, spin up
an ADF, then access a mounted hard disk. Check each light and simultaneous
activity.

CM5 uses [RP1 bank 0 SYS_RIO](https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf).
The boot firmware must have configured the RP1 PCIe window. If the PCIe2
link is down at startup the driver logs this and skips GPIO access.


## HDMI0 audio

Connect an audio-capable HDMI display or recorder to HDMI0 before powering
on. The CM5 defaults to HDMI. An existing audio preference takes precedence.
For a system previously set to the headphone jack, select HDMI or change
the audio entry in `amiga/dat/bm-amiga.ini` to `audio=hdmi`.

The D0 backend uses the firmware display mode and PHY, checks for active
scanout and feeds the HDMI0 MAI FIFO with a cyclic DMA40 transfer. It uses
an idle channel from 6–10 subject to the device tree mask. No USB polling
or forced HDMI command-line option is needed. HDMI1 and other chip
steppings are outside the tested configuration.

### Playback check

1. Build with `PI=5 CM5_STORAGE_RO=ON bash scripts/build-kernel.sh` and
   use a known-good local ROM and music demo. Leave USB serial, the I/O
   test and profiling disabled. Check for continuous stereo playback
   at the expected pitch after the opening load.
2. Optionally repeat with the serial and profiling options below. The
   `[SOUND]` line reports DMA status, ring position, MAI control, packet
   status, sample rate and cumulative mixer resyncs. Expect an advancing
   position modulo the ring and a stable resync count during playback.

On the official CM5 IO Board, State of the Art played with clear music
with both builds booted into RAM. The instrumented run used DMA channel 7
at 48 kHz stereo with zero resyncs over a minute. The host-mode run was
checked by listening on HDMI0. USB peripherals and capture-level A/V
synchronisation were not measured in this test.

## Standalone eMMC boot

On the official CM5 IO Board, power off and remove J2 (nRPIBOOT) for
normal boot. Connect HDMI0 before power-up. No host program or serial
connection is needed. J2 fitted is the USB provisioning and recovery mode.

### Boot files

Run `bash scripts/setup.sh` to refresh firmware files before building
a multi-board image with the Pi 5 kernel. The image builder requires
`bcm2712-rpi-cm5-cm5io.dtb` alongside the other firmware files and
checks the CM5 kernel, device tree, configuration and initramfs by reading
them back from the boot FAT. The kernel is optional for Pi 3/4-only images.
The CM5 reads the HDMI preference at startup and keeps firmware scanout
without rewriting config.txt or rebooting. Saving settings explicitly
can still update the display configuration.

For an existing eMMC installation, inspect the boot partition's
`config.txt` first. Preserve the local ROM, device tree, settings and
data volume. Back up the selected kernel, copy the new Pi 5 binary under
the name selected by `kernel=`, compare it to the build, and unmount both
volumes before disconnecting. The multi-board image uses `kernel-pi5.img`.
The tested standalone installation uses the following local filenames:

```ini
[all]
arm_64bit=1
enable_uart=1
disable_splash=1
disable_overscan=1
kernel=pi4000.img
kernel_address=0x80000
device_tree=pi4000.dtb
device_tree_address=0x18000000
initramfs pi4000.rom 0x10000000
cmdline=pi4000.txt
```

Here `pi4000.dtb` is the CM5 IO Board device tree, `pi4000.rom` is
the local 512 KiB Kickstart, and `pi4000.txt` supplies the kernel command
line. Keep ROM and disk images private.

### Distinguish EEPROM failure from kernel failure

A repeating three-long, one-short green LED pattern indicates an
[SPI EEPROM error](https://www.raspberrypi.com/documentation/computers/configuration.html#led-warning-flash-codes).
Check this before replacing the eMMC image. On the test module we
restored the official BCM2712 EEPROM with eMMC first (`BOOT_ORDER=0xf461`).
The prior kernel then booted from the same disk, identified 61,071,360
sectors and mounted BenchBoot as DH0. A second cold boot with the current
USB host kernel, profiling and serial disabled, reached Workbench directly.

EEPROM recovery replaces bootloader settings. Preserve any custom
configuration and check for write protection or a managed secure-boot
policy first. For a standard CM5, follow Raspberry Pi's
[Compute Module instructions](https://www.raspberrypi.com/documentation/computers/compute-module.html#compute-module-eeprom-bootloader)
and use the BCM2712 [usbboot recovery5 directory](https://github.com/raspberrypi/usbboot/tree/master/recovery5).
Keep power stable through programming. Verify the recovery result and
EEPROM hash in the local rpiboot metadata before powering off and removing
J2. Keep the metadata private. No OTP change or eMMC reformat is needed.

## USB-A input on the official CM5 IO Board

Both the regular kernel and the full USB-C diagnostic kernel service
the two Type-A sockets. The storage-only I/O test stops before guest startup.
The xHCI driver trains the internal PCIe2 link if needed, checks for the
RP1 endpoint (1de4:0001), and polls both event rings on CPU 1. Each
controller has its own DMA pool. The external PCIe1 slot is unused unless CM5_NVME is enabled.

The supported input paths are HID boot keyboards, boot mice with optional
descriptor-based wheel reports, and descriptor-based HID joysticks and
gamepads. A gamepad must expose a joystick or gamepad application collection.
Select a controller's generic HID mode for testing. Vendor-specific Xbox
interfaces, USB storage and USB audio on RP1 are outside this change.
Attach devices to a USB 2 hub before connecting it. Downstream hub changes
are not monitored. Reconnecting at the root socket re-enumerates that socket.

### Regression checks

Run `scripts/test-cm5-hid.sh` for synthetic HID tests. The full
`scripts/test-cm5-perf.sh` suite includes these checks.

For a hardware run, use the full RAM boot below with a ROM. If using
Workbench, provide a bootable DH0 on the data partition. A failed
read-only FAT metadata write now discards its dirty cache entry so
later directory lookups can still find DH0. In a serial build:

1. Check for `[RP1]` host 0 and host 1, then the device VID/PID and
   `Configure Endpoint 1` (success). The counters report activity
   without printing typed characters.
2. Move, click and scroll on each port. Disconnect and reinsert on
   the same port. Check the Workbench pointer and menus again.
3. With a keyboard, test key down, repeat, release, modifiers and F11.
4. With a HID pad, check directions, neutral, fire, remapping and release
   on disconnect in an Amiga joystick tester. Repeat in the regular build.

The hardware check used a 0000:3825 mouse on both sockets. The USB log
showed decoded motion, button transitions and wheel input, with successful
re-enumeration. After a cold eMMC boot with USB serial and profiling
disabled, the pointer and both buttons worked in Workbench. Keyboard
and gamepad checks used synthetic reports only.

## Checking eMMC persistence

A provisioned data volume can have `amiga/config/A4000.uae` without
`amiga/dat/bm-amiga.ini`. The first settings save creates the INI.
The model file must already exist. Both targets are checked before
the model is rewritten. The two writes are separate, so wait for
the save to finish and disk activity to stop before removing power.

Hardware regression on the official IO Board with 32 GB eMMC

1. Preserve both configuration files and boot `config.txt`, recording
   any missing files. Use a test volume with the model and no INI.
2. In a temporary writable RAM build after configuration loading, create
   a new file with 66,049 bytes. Byte `i` starting at zero is
   `(37*i + 13*(i >> 8) + 91) & 255`. This crosses two 32 KiB cluster
   boundaries and ends partway through a sector.
3. Set mouse speed to 125%, stereo to index 3 and keyboard joystick to
   layout 2. Call `bm_osd_save_restart(NULL)` with no pending restart.
   Expect zero. Invalidate the FAT cache, reopen and compare every byte.
4. Cold boot a separate reader with `CM5_STORAGE_RO=ON`. Before changing
   any settings, check runtime values 125, 3 and 2 and compare the file
   again. On the tested CM5 all 66,049 bytes and all three values matched.
5. Mount through the USB storage gadget after another power cycle.
   Independent host checks confirmed the pattern, `maus=125`, `stereo=3`
   and `joyport1=kbd1`. The boot configuration was unchanged. Restore
   the original files, remove only test artifacts and unmount both
   partitions before returning to standalone boot.

## USB-C serial and eMMC on the official CM5 IO Board

The default Pi 5 kernel retains USB host mode. For a CDC ACM serial
console build with the following options.

```sh
PI=5 CM5_USB_SERIAL=ON CM5_STORAGE_RO=ON CM5_PERF=ON bash scripts/build-kernel.sh
```

The BCM2712 USB 2 port on J11 becomes a device. The TinyUSB keyboard,
mouse and mass storage host worker cannot use the same port at the same
time. Core 1 polls DWC2 and mirrors kernel output to USB. This is a
diagnostic build with different CPU and USB load. UART10 remains
available. The USB console is output only except for the restricted Wi-Fi setup
records in [read-only lab builds](Remote-Lab.md). It exposes neither a shell
nor a disk. It uses a development VID/PID for bench tests only. Assign
a product identity before distribution. The 64 KiB buffer drops new
bytes when full. Open the port promptly to collect boot output.

The SDHCI driver tries SD first and falls back to MMC CMD1 on BCM2712
when CMD55 fails. It assigns an RCA and reads capacity from EXT_CSD.
For initial compatibility it uses 25 MHz, single data rate and a
one-bit bus. Only the 512-byte sector user area is accepted. Hardware
checks covered both sector reads and file writes. Use
`CM5_STORAGE_RO=ON` for read-only diagnostics. The
[AmigaDOS integrity test](../benchmarks/README.md#cm5-amigados-storage-and-soak)
requires a writable test volume.
Pi4000 expects a FAT data partition. A Linux root partition cannot
serve as the Pi4000 data volume. A separate [NVMe hardfile backend](CM5-Platform.md#wp132-nvme-data-drive) is optional.

### Reproduce the non-destructive RAM test

Use the normal cross toolchain, Python 3, mtools, a matching CM5 IO
device tree and [Raspberry Pi usbboot](https://github.com/raspberrypi/usbboot).
The script builds a fresh 32 MiB RAM disk and verifies every file. The
output directory must be new. The dedicated test does not need a ROM.

```sh
scripts/cm5-ram-test.sh /path/to/usbboot /path/to/bcm2712-rpi-cm5-cm5io.dtb work/io-test
/path/to/usbboot/rpiboot -d work/io-test
ls /dev/cu.usbmodem*
python3 scripts/cm5-serial.py work/io.log --port /dev/cu.usbmodem101 --seconds 15
```

Fit nRPI_BOOT on J2 with power off. Attach USB-C data and power at J11.
If already running the Linux storage gadget, unmount the disks before
rebooting. Use the actual serial device name (Linux typically uses
/dev/ttyACM0). A successful firmware transfer alone does not prove boot.

The test stops before guest startup. It checks the first sector and
the first eight sectors and prints POSIX cksum values and a heartbeat.
Compare with independent values from the same eMMC. On Linux verify
the device identity first, then read the following.

```sh
cat /sys/block/mmcblk0/size
dd if=/dev/mmcblk0 bs=512 count=1 | cksum
dd if=/dev/mmcblk0 bs=512 count=8 | cksum
```

Use the sector count and first column from each cksum. The following
example is specific to the original test unit and partition table.

```sh
python3 scripts/cm5-serial.py work/io.log --check 61071360 3779140968 3960467336
```

For the full emulator, pass a local 512 KiB Kickstart image as the
fourth argument to cm5-ram-test.sh and choose a fresh output directory.
This includes the ROM in boot.img. Keep it private. The build retains
read-only storage and enables per-second CM5 counters. Record with
cm5-serial.py and process the resulting log with scripts/cm5-report.py.
Counters can continue after a CPU0 exception. Check for exceptions
and nonzero guest activity before interpreting performance.

### Long-run findings on the 8 GiB CM5

The two-boot AmigaDOS test passed on the official IO board with 32 GB
eMMC. Both 131,597-byte files matched after a power cycle. Deletion
and subsequent absence checks succeeded. A directory staged over USB
had disappeared after a prior unmount and power cycle. This run staged
the files in Pi4000 instead. The cause of that earlier loss is unknown.

The first soak on fed12a7 with temporary serial instrumentation failed.
Four five-job cycles and four jobs of cycle five ran normally. At about
104 minutes Rift returned in two seconds. ADoom then reported
`Can't allocate dbuffer information` in cycles six and seven. Demo
return codes alone gave false positives. Peak sampled temperature was
73 C at 2400 MHz. No throttling, display drops or audio resyncs were
reported. Free ARM heap held at 8,791,648 bytes after startup. This
does not measure guest Chip or Fast RAM.

WP41 adds an Exec meter around each job. Keep the complete PBTrial
directory. Compare pre, clean (after FLUSH) and post snapshots, including
the largest Chip and Fast blocks and individual library open counts.
Use the memory command in benchmarks/README.md. On Mac, seven short
ADoom launches increased the asl.library open count by seven without
progressive memory loss. Compare the board trajectory across Rift and
the next ADoom launch before attributing the failure to that reference.
Verify the revised CM5 clock reporting, run six complete cycles plus
a clean seventh and check the standalone floppy and interactive tools
separately. The guest allocation failure remains open.

### WP44 – shared CLI failure reproduced on Mac

The Mac guest reproduced the cycle-five short Rift return and both
subsequent ADoom failures. Three demo launches per round consumed
signals in the parent CLI. A fresh boot with just two free parent
signals reproduced both symptoms without running the earlier cycles.
The PBTrial generator now builds Child alongside Meter and uses a
synchronous child shell per job, preserving the one-boot sequence.
Regenerate the kit before the next board soak. Compare the post-job
signal masks in memory.jsonl with the pre-job values. Board confirmation
is still needed. See [Mac soak tests](Host060.md#wp44--reproducing-signal-exhaustion).

### WP45 – guest resource cleanup

Regenerate PBTrial to include Guard inside the child shell. Check the
ASL open count before and after ADoom and compare clean free Fast RAM
at the same job across loops. PBTrial takes its clean sample before
launch, while the Mac soak takes it after each job. See the
[Mac cleanup tests](Host060.md#wp45--benchmark-resource-cleanup).
Testing the updated kit on CM5 remains outstanding.

### Official CM5 IO Board cooling for accelerated benchmarks

Use `PI=5 CM5_IO_FAN=ON bash scripts/build-kernel.sh` with the four-pin
fan connected to the official IO board. See the [PWM cooling policy and
Wi-Fi qualification](CM5-Platform.md). Leave the option off on carriers
with different wiring. The separate stock 68000 kernel is unchanged.

With CM5_PERF enabled the USB log reports rising tach edges over five
seconds. Polling can miss edges, so treat the count as an activity check.
Confirm airflow and watch the temperature and clock in the HEALTH lines.
The flags field is hexadecimal. Separate transient clock reductions from
application performance when comparing runs. The fan setting is a build
option and must be included again when deploying a new kernel.

The [CM5 device tree](https://github.com/raspberrypi/linux/blob/rpi-6.12.y/arch/arm64/boot/dts/broadcom/bcm2712-rpi-cm5.dtsi)
describes fan polarity. The [RP1 pin controller](https://github.com/raspberrypi/linux/blob/rpi-6.12.y/drivers/pinctrl/pinctrl-rp1.c)
documents the bank offsets.

### WP82 partial soak

On the 8 GiB CM5 the original guarded ADoom launch could not find its WAD.
The explicit directory fixed this. Two complete cycles and the first three
jobs of cycle three returned, including three full ADoom timedemos at
48.6 fps. The run was stopped during Starstruck as temperature peaked at
86°C and the CPU clock fell as low as 1500 MHz. The fan was inactive.
There were no reported display drops or HDMI resyncs. This run used a
temporary RAM overlay on the read-only eMMC volume. It did not reach the
previous cycle-five failure, so the seven-cycle qualification remains open.

### WP122 full soak and regression

The [seven-cycle Wi-Fi run](CM5-Benchmarks.md#wp122-hardware-results)
completed all 35 AmigaDOS jobs on one guest, including cycle-five Rift
and both subsequent ADoom timedemos. This closes the repeated batch
qualification left open by WP82 for the fan-enabled, guarded trial.
