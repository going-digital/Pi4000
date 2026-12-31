# Planned

What is still to come, roughly by importance. Finished items move to the
release notes and disappear from here.

## Next

- **Choosing the access point in the WLAN menu** – when several devices send
  the same network name (router and repeater), Pi4000 takes the strongest; a
  choice in the menu would let you pick a specific one.
- **USB gamepads and USB sticks on the Raspberry Pi 4 / 400** – keyboard and
  mouse work through Pi4000's own xHCI driver for the VL805; other device
  classes are not tested there yet.

## CM5 follow-up

- Bring up onboard Wi-Fi and SMB file transfers between the Mac and Pi4000.
  Add a SANA-II Ethernet interface for AmigaOS network tools and test it
  alongside SMB, including reconnects and transfers during emulation.
- Extend [CM5 platform qualification](docs/CM5-Platform.md) beyond the one-hour
  PWM run and NVMe gap test to four hours of load, a disposable guest volume and
  receiver-side HDMI timing and A/V capture.
  Add an optional compatible fan connector and control circuit to TheA1200plus.
  Check its pinout, power budget and GPIO assignments before PCB layout.

## Emu68 CPU emulation

- **68060** — [Experimental builds and paired boot checks](docs/68060.md)
  cover CPU identification, integer handlers, task switching, extended
  arithmetic and the guest MMU. Keep 68040 as the default. The
  [short Wi-Fi trials](docs/CM5-PERFORMANCE.md#cm5-io-board-results)
  passed the core probes, CheckVectors and a warm reset. Improve
  MMU throughput and test the full timedemo, range and denormal recovery,
  device accesses, asynchronous interrupts and cache coherency on CM5.
  Test paired images, AGA demos and an extended 060 stability soak. Cold reset selection through F11 remains open.

## TheA1200plus enhanced Amiga research

- **68060+** — Once the standard 68060 model is validated, offer an
  optional CPU model for the enhanced fantasy Amiga. Use the JIT to run
  selected integer and floating-point instructions that a real 68060
  traps for software emulation. Document the differences and compare
  compatibility and performance against the standard 68060 model.
- Explore an optional enhanced Amiga profile in the spirit of the ZX Spectrum
  Next. Inventory CD32 peripherals and identify software that could use them.
  Compare Akiko-compatible chunky-to-planar conversion with optimized 68k
  routines under Emu68 on CM4 and CM5. Measure full frame time, including
  register accesses and memory copies, and verify identical bitplane output.
  Assess compatibility with existing CD32 software separately from the
  benefit to new applications. Keep the standard Amiga profile unchanged.

## AGA+ development

See the [draft AGA+ specification for TheA1200plus](docs/AGA-PLUS.md).
Treat the limits as targets until measured on CM4 and CM5. Keep the
enhanced profile optional and preserve the current A4000 default.

### Platform and first prototype

- [ ] Add F11 profiles for A500, A500+, A1200, A4000, A4000/060 and
  TheA1200+. Track CPU compatibility independently of the speed limiter.
- [ ] Prototype AutoConfig discovery, version and capability registers,
  shared RAM, event handling, reset and snapshot compatibility.
- [ ] Test 8, 16 and 32 MiB shared windows. Research extended Chip RAM
  addressing, DMA, legacy aliases and JIT invalidation separately.
- [ ] Demonstrate a scrolling indexed background, native AGA foreground
  and tear-free buffer flips from 68k code on CM4 and CM5.
- [ ] Publish VASM includes, C headers, GCC and VBCC examples, Blitz Basic
  and AMOS bindings. Build a memory inspector, profiler and Copper and
  blitter debugging tools.

### Graphics, sound and processing

- [ ] Port Picasso96 uaegfx to CM5 and accelerate RTG fills and copies.
- [ ] Extend chunky display to RGB565 and XRGB8888, progressive output,
  four scrolling layers, 1,024 colours, colour keys and alpha blending.
- [ ] Target 128 sprites up to 256 pixels wide with transforms, groups,
  collision detection, priority and per-sprite palette selection.
- [ ] Prototype Copper+ beam waits, 32-bit writes, arithmetic, branching,
  bounded loops, blitter synchronisation and per-line affine effects.
- [ ] Build the Blitter+ command queue and scalar reference operations.
  Add format conversion, transforms, blending, decompression and basic
  3D primitives. Benchmark NEON before considering VideoCore acceleration.
- [ ] Develop Paula+ with up to 32 extra voices, 8/16/24-bit PCM, stereo
  mixing, interpolation, envelopes, effects, Copper timing and AHI.
- [ ] Extend 68060+ research to bit operations, arithmetic, floating point,
  memory acceleration, counters and SIMD, including AMMX compatibility.
- [ ] Evaluate a DSP command interface for synthesis, FFT, vector, matrix
  and image operations before considering programmable DSP code.

### Peripherals and validation

- [ ] Benchmark eMMC acceleration, investigate NVMe and implement CD32
  ISO mounting and CD audio. Track Akiko and networking above.
- [ ] Evaluate a guest USB controller, USB MIDI via CAMD, CD32 gamepads,
  analogue sticks, extra buttons and simultaneous two-player input.
- [ ] Integrate network time with an optional hardware RTC.
- [ ] Build the two-player shooter showcase with parallax, sprites,
  transparency, transforms, Copper lighting and 16-channel tracker audio.
  Run PAL and NTSC load tests and publish a common CM4/CM5 feature set.

## Later

- **USB storage (SSD, stick) as a drive for the Amiga** – first as an extra
  drive next to the SD card, booting from USB after that. On the Pi 3 it brings
  robustness rather than speed (USB 2.0).
