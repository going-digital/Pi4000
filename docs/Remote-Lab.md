# Pi4000 development tests over Wi-Fi

WP94 and WP108–121 are experimental. Both branches include the board
endpoint, Python controller, guest timing probe, Mac network adapter and
standalone tests. The full Mac 68060 emulator and Amiga network driver
live on cm5. Use that checkout for the AmigaOS boot test. The cm4 copy
of cm5_guest.c is linked only into the standalone Mac uplink test.

## Boundaries

Keep this on an isolated development LAN. One trusted controller and one
fresh 32-byte key per device. The device accepts synthetic Amiga input,
including commands at an open AmigaDOS prompt. Treat anyone with the key
as having keyboard access. Keep private data and credentials out of captures.
HMAC-SHA256 authenticates packets. Traffic, including key codes, screenshots
and sound, is visible on the wire. Do not expose UDP 40768 outside the LAN.
Use a fresh key for each deployment, store it outside the repository and
remove it after testing. The board stores it as a plain binary file.

PI4000_LAB defaults to OFF. Enabling it requires a lab kernel, a key file
and a working Wi-Fi configuration. The cm4 lab build suppresses its legacy
web and SMB services. The cm5 branch uses CM5_WIFI and the normal profile
store. Leave CM5_SMB off during initial tests. The ordinary lab image has no reset or
installation command. Keep a recovery path available.

## Managed CM5 on eMMC (WP114–117)

For a dedicated development board, start with a working Pi4000 eMMC
installation, fan and a local recovery cable. Keep the original kernel,
ROM, DTB and command line. Back up config.txt as original.txt. Identify
both eMMC partitions by device and capacity. An attached SSD may also
have a volume called bootfs. Use a trusted LAN, and remember anyone with
the media can read the Wi-Fi PMK and controller key.

Build twice from the repository root, changing GB if necessary.

```sh
set -e
for role in recovery trial; do
  PI=5 PI4000_LAB=ON CM5_STORAGE_RO=ON CM5_LAB_ROLE="$role" \
    CM5_WIFI=ON CM5_WIFI_COUNTRY=GB CM5_IO_FAN=ON CM5_USB_SERIAL=ON \
    CM5_PERF=ON bash scripts/build-kernel.sh
  cp work/build/Emu68-pi5.img "$role.img"
done
```

On a mounted Pi4000 data partition with no existing profile or key,
use a trusted terminal. Keep the Mac key private and outside the repository.

```sh
mkdir -p ~/.config/pi4000
python3 tools/lab/install_profile.py /Volumes/PI4000 --key ~/.config/pi4000/cm5.key
```

The helper creates amiga/dat/cm5wifi.bin and p4lab.key exclusively. A
saved profile starts Wi-Fi automatically. The controller uses the same
key across reboots. Rotate both copies when decommissioning or changing
operators. Reinstall the profile when the network changes.

On the eMMC boot partition copy and verify recovery.img and trial.img.
Use the original config with only the kernel line changed to
`kernel=trial.img` for tryboot.txt. Put `kernel_watchdog_timeout=15` in
its active section. Last, select `kernel=recovery.img` in config.txt.
Do not set tryboot_a_b for this single-partition arrangement. Safely
unmount, remove J2 with power off and boot. To undo, use J2 and USB
storage mode, restore original.txt as config.txt and remove the two
credentials from the data volume. Rotate exposed keys.

```sh
lab() {
  python3 tools/lab/controller.py --host "$BOARD" --key ~/.config/pi4000/cm5.key "$@"
}
lab status
lab guest-reset
lab reboot
# Wait for the recovery controller to return before continuing.
lab trial
# Once the trial responds, keep it alive while testing.
lab watch 120
```

To verify a rollback instead of maintaining the trial, stop any other
controller, start a trial and run this once the trial has joined.

```sh
python3 tools/lab/check_rollback.py --host "$BOARD" --key ~/.config/pi4000/cm5.key
```

The check sends one status request, then uses discovery only until the
recovery role returns. It verifies a new session, uptime and frame progress.
A DHCP change during reboot will cause a timeout at the old address.

Set BOARD to the CM5 address. A DHCP reservation is useful. Commands
are authenticated and sequenced. An acknowledgement confirms acceptance,
not completion. Check the reported role and fresh counters after boot.
The guest reset uses the existing 68k block boundary handler. A board
restart waits 750 ms for its reply to leave. A trial cannot request a
second trial. Normal builds omit all three commands.

The network worker services a 15-second PM watchdog only as frames
advance. The trial requires a new authenticated session request within
90 seconds of worker startup and every 90 seconds thereafter. Discovery
alone and duplicate replies do not renew this lease. Expiration stops
feeding the watchdog until reset. Recovery does not require the Mac to
stay online. A deliberate pause in frame production can trigger a reset.
This checks worker and video progress, not arbitrary guest correctness.
This uses Raspberry Pi [tryboot and kernel watchdog settings](https://www.raspberrypi.com/documentation/computers/config_txt.html)
and the [firmware reboot flag](https://github.com/raspberrypi/linux/blob/rpi-6.12.y/drivers/firmware/raspberrypi.c).
Keep USB recovery available for storage failure, broken recovery images
or faults outside watchdog coverage. For signed remote trial uploads, install the optional
[WP118 deployment receiver](CM5-Deployment.md).

### Hardware observations

An 8 GiB CM5 on the official IO Board ran from dedicated power with J2
removed, no USB data link or display, a 32 GB eMMC and a 1 TB NVMe SSD.
The earlier Mac-powered connection disappeared during key exchange.
The saved EEPROM image had BOOT_ORDER=0xf461 (eMMC first). No EEPROM
change was required.

* The recovery kernel joined automatically. Guest reset took the frame
  counter from 1,642 to 16 while board uptime continued. Workbench
  returned with an identical framebuffer.
* Remote reboot returned to recovery. The next one-shot boot identified
  itself as trial. With only discovery traffic after the final status,
  recovery returned in 141.76 seconds including reboot and Wi-Fi startup.
  The new session showed forward frame progress, 38.4 °C and no throttling.
  Workbench matched the reference again.
* This exercises watchdog expiry after the trial starts. Early boot
  corruption, arbitrary guest hangs and radio loss were not injected.

## Prepare a target

Generate the key on the Mac, copy the same file to the root of the Pi4000
data volume as p4lab.key and protect the Mac copy. Build for the branch in
use. Replace GB with the correct local country code.

```sh
python3 tools/lab/controller.py --key ~/p4lab.key keygen
# cm4 branch, Pi 400 or wireless CM4
PI=4 PI4000_LAB=ON bash scripts/build-kernel.sh
# cm5 branch, CM5 IO Board, experimental radio, first test read-only
PI=5 PI4000_LAB=ON CM5_WIFI=ON CM5_WIFI_COUNTRY=GB CM5_IO_FAN=ON CM5_STORAGE_RO=ON bash scripts/build-kernel.sh
```

Follow the branch's normal kernel installation instructions. For a read-only
USB diagnostic boot you can also supply both settings at runtime as below. A monitor is optional
once the board boots and joins Wi-Fi. For first bring-up retain USB diagnostics
and verify boot without an HDMI sink before relying on Wi-Fi. Physical HDMI
timing and audio synchronisation require a separate observation. Pi 500
radio and boot behaviour still need independent qualification.

## Headless CM5 over USB-C

The diagnostic kernel combines the CDC console, Wi-Fi, lab service, read-only
storage and the IO Board fan. Set the correct local regulatory code before
building. For example, the UK test used

```sh
PI=5 PI4000_LAB=ON CM5_IO_FAN=ON CM5_USB_SERIAL=ON CM5_STORAGE_RO=ON \
  CM5_PERF=ON CM5_WIFI=ON CM5_WIFI_COUNTRY=GB bash scripts/build-kernel.sh
```

This read-only USB lab configuration and the managed images bundle the pinned 43455 files
in the kernel. Retain the firmware licence with any distributed images.
Use the normal CM5 USB RAM boot procedure with J2 fitted and the fan
connected. Supply your existing ROM, device tree and Pi4000 data volume.
A 0 × 0 firmware display and zero HDMI presentation count are expected
without a monitor. Inspect the separate [LAB] frame counter and [FAN] log.
The counter should advance by roughly 250 every five seconds on PAL.

Allow startup to finish. In a local terminal on the Mac, substitute the
board's actual serial device. Keep an existing serial reader in raw mode
or close it before opening the port. Avoid sending other data concurrently.

```sh
PORT=/dev/cu.usbmodem101
python3 tools/lab/provision.py "$PORT" scan
python3 tools/lab/provision.py "$PORT" join --key ~/p4lab-session.key
```

Use a fresh key filename. Enter the exact SSID and WPA2-Personal password
at the local prompts. The Mac derives a network key locally and sends
that credential, the SSID and a fresh controller key over the trusted USB
cable. The USB record has a checksum for transmission errors. Treat the
cable and both computers as trusted. The generated file holds only the
controller key. The guest and serial logs do not receive the passphrase.
Serial logs can identify the networks and addresses, so keep them private.

Wait for the serial [LAB] line to show an IPv4 address and controller=1.
On an idle desktop use the following checks, substituting that address.

```sh
python3 tools/lab/test_board.py --key ~/p4lab-session.key --host "$BOARD" --mouse /tmp/cm5-observation
python3 tools/lab/provision.py "$PORT" off
```

The optional mouse check sends a relative movement and its inverse with
no buttons. A silent audio capture is normal on an idle desktop. The off
command ends the USB-provisioned session and turns off the radio. Remove
power to discard all remaining RAM contents. The session does not modify
saved profiles, eMMC boot files or EEPROM.

## Controller

Use the board's IP, or use a local subnet broadcast address with discover
to find the device that shares this key. Client isolation can prevent this.
Use the discovered unicast address for subsequent commands.

```sh
lab() { python3 tools/lab/controller.py --key ~/p4lab.key --host "$BOARD" "$@"; }
BOARD=192.168.1.255
lab discover
BOARD=192.168.1.42
lab status
lab watch 30 > telemetry.jsonl
lab screen frame.ppm
lab audio sample.wav
lab mouse 10 4 0
lab joy 0 0 1
lab joy 0 0 0
lab key 0x40
lab key 0xc0
```

Key takes a raw Amiga code including the release bit. Mouse arguments are
signed X and Y deltas and a button mask. Joy takes signed high and low
bytes of JOY1DAT and fire (0 or 1). Send neutral states after holding inputs.
Events apply at the next emulated frame. Use an idle target without competing
local input. The Mac fixture models the mouse buttons and joystick fire
used in the tests. USB enumeration and actual peripherals require hardware.

Status reports the board family and build revision on discovery. The counters
include milliseconds, video frame, stereo sample frames, JIT translations,
temperature in millidegrees C, throttling bits, applied and pending input,
and fan tach edges with the sample interval. Zero fan interval means unavailable.
A missing temperature appears as null. CM4 does not publish JIT totals.
Sampled tach edges can undercount. The Mac emulator runs unpaced. Its
wall-clock timings cannot predict hardware performance.

Screenshots are raw, undoubled 800 × 286 RGB PPM files before HDMI scaling.
Audio comes from the Paula mixer before HDMI, as stereo signed 16-bit WAV.
The sample command requests 48,000 frames at the reported mixer rate.
The two captures are independent. A missing response or stalled capture
is a failed observation, never proof of a hardware crash.

## Benchmark jobs

For unattended CM5 tests, use [the Wi-Fi suite runner](CM5-Benchmarks.md).
The following keyboard-based procedure works with the legacy shell fixture.

```sh
vasmm68k_mot -quiet -m68060 -Fhunkexe -DP4LAB -o LabSpeed tests/cm5_speed.s
# Install LabSpeed in C: on a disposable test system, then focus an idle Shell.
lab run tools/lab/speed.json results-01
```

Launchers must already be installed. The command field uses unshifted
Amiga keyboard codes for letters, digits, space, dot, slash and hyphen.
The guest sends STX, the report name, LF, text and ETX as bytes to
$DFF1FE. Keep reports below 1,024 bytes, with a unique name per job.
The completion marker must follow the work. Only one report is buffered.
A plan supplies a command, report name, expected text, timeout in seconds
and optional stereo sample count (1–96,000). The controller records
before/after counters, JSON Lines telemetry, the report, RGB image and
optional WAV. The speed probe validates three sets of six hexadecimal
fields and converts E-clock ticks to milliseconds. Captures follow the
report, so the application must remain visible or playing for capture.
For an in-progress observation use screen or audio in a separate test.
Timeout and temperature limits stop the controller's plan. They do not
stop a workload already running on the board.

## Mac tests

Use Python 3, pkg-config and libslirp 4.9 or later (tested with 4.9.9).
The adapter uses user-mode networking without TAP. The shared test
sends UDP and TCP through Pi4000 NAT to temporary loopback sockets.

```sh
python3 -B tools/lab/test_protocol.py
bash tools/lab/test-uplink.sh
# Additional cm5-only boot test with the existing private WP49 fixture
PI4000_LAB=ON bash scripts/m68060/build-host.sh /tmp/lab-host
bash tools/network/build.sh /tmp/lab-net
python3 -B tools/lab/test_host.py /tmp/lab-host/host "$ROM" "$BOOT_TREE" /tmp/lab-net /tmp/lab-test
```

Use a fresh output directory. The boot test requires the WP49 Workbench
tree described in CM5-NETWORK.md, including C:Report. It uses UDP 40769
on loopback for the Amiga echo test, injects a CLI benchmark, verifies its
report and captures a separate Paula tone. The private output tree contains
a key and a boot disk. Share only the run and tone result folders.

A lab-enabled Mac host starts the controller endpoint only when P4LAB_KEY
names a valid file. It listens on 127.0.0.1 and uses P4LAB_PORT or 40768.
M68060_UPLINK=on separately enables outbound networking through the Mac.
Use only trusted guest images. The loopback mode additionally permits
10.0.2.2 to reach Mac services. M68060_TEST_NET remains a separate offline
fixture and cannot be combined with the uplink.

## Transport and qualification

The authenticated UDP header is big-endian 4s, B, B, Q, I, I, I for P4L1,
operation, status, session, sequence and two arguments. The tag covers
the header and payload. Discovery echoes a fresh controller challenge and
returns the session, sequence and build. The device derives its session
from the device key, link-up counter time, MAC and IPv4 address. No
persistent replay database is maintained. Use one controller at a time.
Requests advance in sequence and an exact duplicate repeats the last
response. Captures use 1,024-byte chunks. No arbitrary memory, file
transfer or host command interface is provided.

Mac tests cover packet authentication, retransmission, device input,
guest completion and in-process RGB/PCM data. The official CM5 IO Board booted
from USB without HDMI. Lab builds keep the software renderer running even
when firmware reports no display. An authenticated Wi-Fi session captured
800 × 286 Workbench pixels and 12,000 silent stereo frames at 27,928 Hz.
The frame counter advanced 250 times in 5,001 ms, with no throttling and
a live fan tachometer. This measures emulation speed, not streaming FPS.
A separate mouse check changed only the pointer area and the return
capture was byte-identical to the initial desktop. USB off removed the
IP address and disabled the controller.

[WP122](CM5-Benchmarks.md#wp122-hardware-results) verified long-running
jobs and active mixer captures over Wi-Fi. [WP204](CM5-Benchmarks.md#headless-visual-floating-point-and-input-regression-wp202204)
verified injected Shift down/up, relative mouse movement, both mouse
buttons, joystick direction, fire and release through the Amiga guest.
RF interruption, automatic reconnection under controlled conditions and
latency under load still need hardware checks.
