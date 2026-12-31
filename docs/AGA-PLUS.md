# AGA+ for TheA1200plus

**Draft 0.1 · Design proposal · No released programming interface**

AGA+ is an optional virtual expansion for Pi4000. The first milestone is a
68k program that draws a chunky background, scrolls it behind a native AGA
foreground and flips buffers on vertical blank. It should run unchanged
on CM4 and CM5, with or without AmigaOS running after setup.

This document proposes guest-visible behaviour. Register offsets, bit
assignments and resource limits are provisional. Nothing here advertises
a feature in the current kernel. See the [implementation roadmap](../ROADMAP.md#aga-development)
and [current CM5 status](CM5.md).

## 1. Machine profiles

Select a profile in F11 and apply it on a cold guest restart. Save the
profile separately from the CPU speed limiter. Preserve existing configurations
and default to the current A4000 profile. Never switch on extensions merely
because the host is a CM5.

| Proposed menu entry | CPU | Chipset | Purpose |
|---|---|---|---|
| A500 | 68000 | OCS | Early games and demos |
| A500+ | 68000 | ECS | ECS software |
| A1200 | 68020 | AGA | Stock A1200 software |
| A4000 | 68040 | AGA | Current baseline |
| A4000/060 | 68060 | AGA | High-end classic compatibility |
| TheA1200+ | 68060+ | AGA+ | Enhanced software |

The profiles are targets. The [experimental 68060 build](68060.md) needs
guest validation. The earlier CPU models still need separate emulation work. During development, test AGA+ with the existing
68040 JIT so graphics work can proceed independently.

Classic profiles expose no AGA+ expansion, interrupts or extra DMA.
Keep the existing custom register addresses, Chip RAM aliases, Copper
lists, Paula timing and PAL/NTSC beam behaviour intact. On reset, stop
extension work before releasing memory, silence extra voices, discard
pending flips and clear extension interrupts. Never resume an enhanced
snapshot on a machine missing a required feature.

## 2. Compatibility contract

Publish one shared CM4/CM5 baseline after both machines pass the same tests.
Additional capabilities are discoverable independently. Software must be
able to fall back without detecting which Raspberry Pi runs the emulator.

| Stage | Proposed guarantee |
|---|---|
| First prototype | Expansion discovery, 8 MiB shared memory, one indexed layer, palette, scrolling, vertical blank flip, polling and interrupt |
| Common baseline candidate | Prototype plus RGB565, ARGB sprites with a measured per-line budget, basic Blitter+ queue and Paula+ stereo mixer |
| Optional extensions | Extra layers, transforms, Copper+, larger memory, higher resolutions, DSP, SIMD and 3D |

The resource targets below are **individual goals**. Do not promise all
maxima simultaneously. Report supported combinations and reject a mode
that exceeds the advertised budget before modifying the active display.

### Discovery and memory

Expose a virtual AutoConfig expansion with a register aperture and a
separately mapped, CPU-readable and writable shared RAM window. Reserve
the expansion identifiers and choose the bus mapping after auditing
existing boards. No fixed guest address or manufacturer ID is assigned here.

An AmigaOS driver discovers the board and arbitrates ownership. A takeover
program can retain the discovered base addresses before disabling the OS.
A bare-metal loader must enumerate the board or provide the same addresses.
Never scan unassigned addresses by trial writes.

- Keep the original low 2 MiB Chip RAM aperture. The [CM5 JIT](../machine/Emu68/src/cm5_jit.h)
  uses that range for self-modifying code checks. Enhanced shared RAM is
  separately reserved and must not enter the general Fast RAM free list.
- Use unsigned byte offsets from the shared window for surfaces, palettes,
  command lists and samples. Offset zero is valid. No host pointers cross
  the interface. Validate ranges with widened arithmetic before access.
- Start with 8 MiB, evaluate 16 and 32 MiB. True extended Chip RAM needs a
  separate design for DMA address width, mirroring, JIT invalidation, OS
  allocation and legacy software that masks pointers.
- The guest publishes complete data before submission. The emulator must
  make those writes visible to the renderer and make completed writes
  visible to the guest. Specify cache maintenance in the SDK for each
  mapping. Do not assume an uncached or coherent mapping by accident.

### Prototype register page

All offsets below are hexadecimal relative to the register aperture.
Use aligned, big-endian 32-bit accesses. The JIT must preserve the order
of device accesses. Reserved reads return zero and reserved writes are
ignored. Write zero to reserved bits. RO means read-only, RW read/write,
WO write-only and W1C write one to clear.

| Offset | Register | Access | Meaning |
|---|---|---|---|
| 00 | ID | RO | `0x4147412B` (ASCII `AGA+`) |
| 04 | VERSION | RO | Major in bits 31–16, minor in 15–0. Prototype 0.1 |
| 08 | CAPS | RO | Bits 0–7 indicate indexed layer, RGB565, XRGB8888, sprites, Copper+, Blitter+, Paula+, DSP |
| 0C | RAM_BYTES | RO | Size of shared memory in bytes |
| 10 | STATUS | RO | Bit 0 active, bit 1 flip pending, bit 2 error latched |
| 14 | FRAME | RO | Guest vertical blank counter, wrapping modulo 2^32 |
| 18 | IRQ_ENABLE | RW | Bit 0 vertical blank, bit 1 flip complete, bit 2 error |
| 1C | IRQ_PENDING | W1C | Sticky events, same bit layout, latched even when masked |
| 20 | SURFACE | RW | Byte offset of the first pixel, four-byte aligned |
| 24 | STRIDE | RW | Bytes between rows, a multiple of four |
| 28 | SIZE | RW | Source width in high word, height in low word |
| 2C | FORMAT | RW | 0 indexed, 1 RGB565, 2 XRGB8888 |
| 30 | PALETTE | RW | Four-byte aligned offset of 256 XRGB8888 entries for indexed mode |
| 34 | SCROLL | RW | Unsigned horizontal and vertical offsets in high and low words |
| 38 | CONTROL | RW | Bit 0 enable layer, bit 1 place above AGA, bit 2 enable colour key |
| 3C | KEY | RW | Transparent source pixel value before palette lookup |
| 40 | SUBMIT | WO | Write a nonzero sequence number to request a flip |
| 44 | DONE | RO | Most recently applied sequence number, initially zero |
| 48 | ERROR | RO | First unacknowledged error, zero when clear |

**Submission.** Writes from SURFACE through KEY update shadow registers.
SUBMIT snapshots them and the indexed palette. Accept one pending request.
Reject zero or a second request while busy. A disabled layer needs no
valid surface. At the next guest vertical blank, apply the entire accepted
state, update DONE, clear busy and latch flip complete. A disable request
releases the last surface at that boundary. Do not reuse a displayed
buffer until its replacement has completed. Sequence numbers must differ
from the previous submission and skip zero on wrap.

**Errors.** Codes 1–5 mean busy, invalid sequence, unsupported format,
invalid geometry or alignment, and out-of-range access respectively.
Reject malformed state without altering the active or pending state.
Require nonzero dimensions, stride at least width times bytes per pixel,
and `SURFACE + (height - 1) * STRIDE + width * bytesPerPixel <= RAM_BYTES`.
Check the full 1,024-byte palette separately. Acknowledge the error event
to clear ERROR and the status bit. The interrupt is asserted while any
enabled event is pending. A simultaneous new event wins over an
acknowledgement. Interrupt routing remains open, so implement polling first.

### First program

Use a 320 × 256 PAL viewport and two indexed buffers. The palette starts
immediately after the second buffer. This test needs 164,864 bytes.

```text
require ID == 0x4147412B and VERSION == 1 and (CAPS & 1) != 0
require RAM_BYTES >= 0x28400
fill palette at 0x28000 with 256 XRGB8888 colours
draw checkerboard at 0x00000 and colour bars at 0x14000
STRIDE = 320
SIZE = (320 << 16) | 256
FORMAT = 0
PALETTE = 0x28000
SCROLL = 0
CONTROL = 3                 # enabled, above AGA
SURFACE = 0
publish writes and SUBMIT = 1
wait for DONE == 1, abort on error or timeout
SURFACE = 0x14000
SCROLL = 1 << 16
publish writes and SUBMIT = 2
wait for DONE == 2, abort on error or timeout
# the checkerboard buffer may now be redrawn
```

For the prototype, major zero requires an exact version match. Use a
timeout of three guest frames with an independent timer fallback. Repeat
with CONTROL set to 1 and an AGA foreground to test layer priority.

## 3. Graphics

Composite in guest coordinates before scaling for HDMI. The prototype
samples source pixel `((x + scrollX) mod width, (y + scrollY) mod height)`.
A matching key leaves the underlying pixel unchanged. In background mode
show the enhanced layer where the native playfield and sprites contribute
no opaque pixel. Preserve a coverage mask from the chipset renderer.
A black foreground pixel must remain distinguishable from the backdrop.
In foreground mode draw above native graphics. Keep the emulator menu last.

| Target | Format and use |
|---|---|
| 320 × 256 PAL or 320 × 200 NTSC | Indexed 8-bit games and software 3D |
| 640 × 512 | RGB565 productivity and adventure games |
| 1280 × 720 progressive | XRGB8888 enhanced applications |

RGB565 uses red in bits 15–11 and blue in 4–0. XRGB8888 is stored as
X, R, G, B bytes. For alpha surfaces use A, R, G, B with straight alpha.
Blend each channel as `(src*A + dst*(255-A) + 127) div 255`. Define
higher-resolution coordinate mapping and interlace handling before
advertising those modes. Keep PAL and NTSC timing independent of the
physical monitor refresh rate.

**Playfields and sprites.** Target four independently scrolling enhanced
layers, 1,024 palette entries in four banks, and 128 enhanced sprites up
to 256 pixels wide. Keep classic sprites separate. Support independent
X/Y scaling, mirroring, rotation, grouping, priority, palette selection,
alpha and collision reporting. Start with untransformed sprites. Publish
per-line fetch and pixel limits, deterministic overflow priority and a
sticky overflow flag before enabling transforms.

**Copper+.** Use a separate bounded command list. Start with beam waits
and 32-bit writes to a whitelist of display registers. Later add conditional
branches, bounded loops, arithmetic, sprite transforms, per-line palette
and alpha changes, affine backgrounds and blitter completion waits.
Define the pixel at which each change takes effect. A stalled wait or
runaway list must never block the host. Disable the list and report a fault
on an invalid target or exhausted instruction budget.

**Blitter+.** Start with copy, overlap-safe move, fill, colour conversion
and chunky/planar conversion in both directions. Add alpha blending,
scaling, rotation, RLE decompression, filled triangles and texture mapping
in stages. Use a bounded asynchronous queue with producer and consumer
counters, immutable submitted descriptors, completion fences, error
reporting and reset cancellation. Reject malformed pitches, ranges and
overlapping destinations for operations without defined overlap behaviour.
Keep a scalar reference implementation, compare ARM NEON results byte
for byte and measure end-to-end time before attempting VideoCore acceleration.

**CD32.** Evaluate Akiko-compatible chunky-to-planar conversion separately
from the block conversion command. Test existing software that probes the
original interface. Compare complete conversion time with optimized 68k
code, including input writes, output reads and memory copies.

## 4. Paula+ and DSP

Preserve the original four Paula channels and filter behaviour. Target
32 additional PCM voices mixed to stereo at 48 kHz. Start with signed
8-bit and big-endian signed 16-bit samples, then evaluate packed 24-bit.
Each voice needs a sample range, loop bounds, rate, gain and pan. Add
interpolation choices, envelopes, filters, buses, reverb, chorus and delay.
Begin with samples in shared RAM. Access to Chip or Fast RAM requires
validated guest mappings and explicit buffer ownership.

Timestamp events against the guest clock so Copper+ can trigger sample
changes consistently. Mix with headroom and saturate at output. On
underrun emit silence for missing samples and increment a counter.
Expose an AHI driver and USB MIDI through CAMD. Test panning, loop
boundaries, clipping, clicks, drift and simultaneous classic playback.

Start the optional DSP as a command processor for audio mixing, synthesis,
filters, FFTs, matrix and vector arithmetic, vertex transforms and image
operations. Define fixed-point ranges, rounding and completion semantics
before acceleration. Evaluate a programmable DSP only after profiling
real applications.

## 5. CPU and system services

Validate a standard 68060 personality before adding 68060+. Keep CPU
identification, system registers, floating-point behaviour and exception
tests independent of clock throttling. Evaluate direct JIT execution of
selected trapped operations, faster multiplication and division, bit
manipulation, block memory operations, extended floating point, SIMD and
performance counters. Assess AMMX compatibility before assigning new
opcodes. Require explicit opt-in and feature detection for each extension.

| Service | Integration goal |
|---|---|
| RTG | Bring Picasso96 uaegfx to CM5, accelerate fills and copies, define display ownership when switching to AGA+ |
| Networking | SANA-II Ethernet for guest tools and Pi4000 SMB over Wi-Fi, with simultaneous transfer and reconnect tests |
| Storage | Accelerated eMMC and optional NVMe, CD32-compatible ISO mounting and CD audio |
| Input | Guest USB controller, CD32 pads, analogue sticks, extra buttons and two-player operation |
| Clock | Network time and optional hardware RTC with a defined source of truth |

These services can ship independently of AGA+. A physical connector,
GPIO or power requirement needs a separate TheA1200plus board review.

## 6. Developer kit and acceptance

Publish a versioned register reference, VASM includes, C headers and
examples for GCC and VBCC. Add Blitz Basic and AMOS bindings, a feature
probe, Copper and blitter debugging, a memory inspector and counters
for frame time, queue depth, stalls, drops and audio underruns.

| Gate | Evidence required on both CM4 and CM5 |
|---|---|
| Legacy isolation | Cold boot and reset classic profiles, confirm no expansion and repeat the classic demo corpus |
| Prototype | Run the two-buffer example under AmigaOS and after takeover. Confirm clean flips, palette capture, wrapping and background coverage |
| Fault handling | Try invalid offsets, arithmetic overflow, busy submission, interrupt acknowledgement and reset during DMA. Verify no out-of-bounds write or stale completion |
| Extended graphics | Compare deterministic frame captures against scalar references, including priority ties, transparency and sprite overload |
| Audio and load | Compare PCM samples and event timing, repeat under storage and network traffic, log temperature, throttling, heap and guest memory |
| Release candidate | Run the showcase for two hours in PAL and NTSC separately. Record frame-time percentiles, missed frames, audio resyncs and memory trends |

**Showcase.** Build a two-player vertical shooter with four scrolling
backgrounds, 128 moving sprites, transparent explosions, rotating enemies,
Copper-driven lighting and a 16-channel tracker score. Target one complete
frame per guest refresh at nominal 50 or 60 Hz. Introduce features one at
a time so a missed deadline can be traced to a particular effect.

**Decisions before freezing version 1.0.** Assign board IDs and interrupt
routing, publish cache and ownership rules, define descriptor layouts
and timing budgets, resolve interlace and RTG coexistence, and measure
which features both modules can sustain. Keep optional features behind
capability checks until their limits are reproducible.
