# WP54 — Stock 68000 qualification on Mac and CM5

The [A500, A500+ and A600 scheduler](A500.md) now runs in a separate
little-endian CM5 test kernel. This lets the 68000 core use the bare-metal
GNU C++ runtime and unwind exceptions. Normal PI=5 builds continue to use
the big-endian accelerated Emu68 kernel. There is no live switching, menu,
USB input or persistent storage in the test kernel. DF0 is write-protected.

## Build and exercise the shared loader

Use an Apple silicon Mac with Git, CMake 3.20 or newer, a C++20 compiler,
Python 3.10 or newer, Pillow, amitools (xdftool) and the [host test tools](Host000.md).
For the board image add aarch64-none-elf GCC with newlib and libstdc++,
mtools and optionally Unicorn 2 for the simulated boot. Run from the
repository root. Supply local paths for the Kickstarts, Amiga Test Kit
and State of the Art ADFs listed in [the host tests](A500.md).
VAMIGATS points to the root of [this pinned test tree](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8).

```sh
work=$(mktemp -d)
bash scripts/m68000/test.sh "$work/moira" "$work/run"
host="$work/run/build/a500"
ctest --test-dir "$work/run/build" --output-on-failure
python3 -B -m unittest discover -s benchmarks
python3 -B benchmarks/a500.py "$host" "$KS13" "$work/screens" --stock \
    --ks204 "$KS204" --ks205 "$KS205" --atk "$ATK" \
    --references "$VAMIGATS" --sota "$SOTA"
python3 -B benchmarks/qualify000.py "$host" "$KS13" "$VAMIGATS" "$work/probes"
PI=5 STOCK_CM5=ON MOIRA_DIR="$work/moira" bash scripts/build-kernel.sh
build=work/build/cm5-stock
python3 -B scripts/m68000/cm5/media.py a500 "$KS13" "$work/stock.bin" --slow --disk "$SOTA"
"$host" --stock "$work/stock.bin" "$work/final.ppm" 12600
python3 -B scripts/m68000/cm5/smoke.py "$build" --dtb "$DTB"
python3 -B scripts/m68000/cm5/smoke.py "$build" "$work/stock.bin" --dtb "$DTB"
sh scripts/cm5-ram-test.sh --stock "$USBBOOT" "$DTB" "$work/ram" \
    "$build/kernel-stock.img" "$work/stock.bin"
```

DTB is the BCM2712 CM5 IO Board device tree and USBBOOT is the usbboot
checkout containing firmware/bootfiles.bin. The last command stages and
reads back a FAT boot image locally. Keep the output private since both
stock.bin and boot.img contain your ROM and any selected disk.

The models are a500, 8372a, 8373, 8372a-8373, a500plus and a600.
PAL is the default. Options include --ntsc, --slow on A500 boards and
--2m on A500+ and A600. The 24-byte little-endian header contains
PI4K0001, four bytes for model index and flags, two 32-bit lengths
and a CRC32 over the first 20 bytes and payload. A 256 or 512 KiB ROM
comes first, then an optional 901120-byte ADF.

## What the Mac checks establish

* All 22 screen checks passed using the packed media loader. The PAL
  A500 with slow RAM reached the State of the Art final card at field
  12600 with the expected image hash. The last non-silent field was
  12486. One run took 35.22 seconds unpaced with worst field CPU time
  6.50 ms and elapsed time 10.95 ms. Scheduling pauses affect elapsed
  time. The host excludes HDMI output and cannot verify audio sync.
* Six vAmigaTS disks ran on each of two profiles. For cycle01vh,
  the 16 bands in the [A500 OCS5](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus/Registers/VPOS/cycle01vh/cycle01vh_A500_OCS5.JPG)
  and [A500 ECS](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus/Registers/VPOS/cycle01vh/cycle01vh_A500_ECS.JPG)
  photographs both decode to $0005, matching the emulated VHPOSR read.
  These labels alone do not establish exact silicon revisions.
  Remaining frame hashes track repeatability. The cont1 CIA test is
  free-running and has separate phase baselines. The ECS Denise ID is
  $00fc. The open bus value on OCS is incidental.
* Unicorn enters stock_main after EL2 startup with simulated timer,
  mailbox, display and DMA registers. The synthetic ROM deliberately
  takes address error vector 3 and turns the border red. A supplied
  ROM instead checks first-field completion. With the IO Board DTB,
  the test checks the circular DMA7 descriptor. EL2 setup, firmware
  interaction, actual HDMI output and sustained throughput remain untested.

## CM5 HDMI0 framebuffer checks

The stock test kernel queries the firmware display dimensions and falls
back to 1280×720 if necessary. On the CM5 IO Board D0, the firmware
reported 1920×1080 at 32 bits but supplied a 3840-byte pitch and
4,147,200 bytes. The kernel rejects that inconsistent allocation and
retries at 16 bits. The RGB565 picture and counters were visible with
normal colours on HDMI0.

Run the synthetic first-pixel and DMA checks for the 720p fallback,
padded 1080p and the observed 1080p retry respectively.

```sh
for mode in 720 1080 1080-16; do
    python3 -B scripts/m68000/cm5/smoke.py "$build" --dtb "$DTB" --mode "$mode" || exit 1
done
```

The [boundary tests](Corpus000.md) used a temporary USB RAM boot with
serial reporting. The RGB checksums cover the guest frame before HDMI
scaling and quantisation. This run did not exercise audio or qualify
standalone playback.

## Physical checks still required

For cycle01vh, provide independent one-field captures from identified
machines using --traces DIR with qualify000.py. Name the files
a500-cycle01vh.csv and 8372a-8373-cycle01vh.csv. Include op,address,data,
vpos,hpos columns with hexadecimal addresses and data and decimal beam
coordinates. Record ACK with the interrupt level in data, R at $dff006
and W at $dff09c. Record every read in the polling loop. Align to the same PAL field boundary as the generated
CSV. Missing reference data leaves measured_events null. Compare blitter,
CIA and interrupt edges on matching chip revisions before claiming exact
timing.

For the CM5 IO Board D0 test, power down, fit J2 and attach HDMI0 and
USB-C. Use `sudo rpiboot -d "$work/ram"` when ready. The image expects
EL2 entry at 0x80000, [initramfs](https://www.raspberrypi.com/documentation/computers/config_txt.html)
at 0x08000000 and the DTB at 0x18000000. A red strip indicates rejected
media or reset failure. HDMI audio requires DMA7 to be permitted and idle.

Read the seven right-hand counters from top to bottom every 100 fields.

1. Completed fields
2. Worst field in microseconds including presentation and audio service, excluding pacing and counter refresh
3. Fields exceeding their nominal duration
4. Audio state (1 running, 0 off, 2 no link, 5 no DMA)
5. MAI error observations, which can include repeated observations of one fault
6. Audio resynchronisations
7. Highest sampled temperature in millidegrees Celsius (0 if unavailable)

Record the counters at the final card and check a capture for lost samples
and A/V drift. Repeat after thermal soak. CM4 needs a separate port and
measurements. Keep AGA demos on the accelerated [benchmark suite](../benchmarks/README.md).
