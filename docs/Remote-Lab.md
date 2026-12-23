# Pi4000 development tests over Wi-Fi

WP94 and WP108–113 are experimental. Both branches include the board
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
Use a fresh key for each test cycle, store it outside the repository and
remove it after testing. The board stores it as a plain binary file.

PI4000_LAB defaults to OFF. Enabling it requires a lab kernel, a key file
and a working Wi-Fi configuration. The cm4 lab build suppresses its legacy
web and SMB services. The cm5 branch uses CM5_WIFI and the normal profile
store. Leave CM5_SMB off during initial tests. This service has no kernel
installer or power-cycle command. Keep a recovery path available.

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

Follow the branch's normal kernel installation instructions. A read-only
boot needs the Wi-Fi profile and key staged in advance. A monitor is optional
once the board boots and joins Wi-Fi. For first bring-up retain USB diagnostics
and verify boot without an HDMI sink before relying on Wi-Fi. Physical HDMI
timing and audio synchronisation require a separate observation. Pi 500
radio and boot behaviour still need independent qualification.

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
guest completion and in-process RGB/PCM data. Board-side lwIP delivery,
headless cold boot, actual radio association, latency, Wi-Fi reconnection,
fan readings and long-running jobs remain hardware checks.
