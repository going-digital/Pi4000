# WP61 — Sprite attachment and collisions

This package covers the stock OCS and ECS renderer. It keeps the
accelerated AGA model unchanged.

* A write to the odd sprite's ATTACH flag now changes pairing from
  that point on the line. Replay starts with each pair's earlier state,
  including when an odd channel is first touched late in the line.
  Sprite reuse can therefore select two palettes on one line.
* The collision pass now uses the CLXCON mask in effect at each part
  of the line. Enabling or disabling an odd sprite after an overlap
  can no longer change that earlier overlap.
* When the Copper sets BPU to zero while the last DMA word drains,
  the stock collision comparator sees zero. The visible pixels still
  drain normally. This model fixes the missing playfield bit in
  sprcoll8 ($8400 to $8401) and sprcoll8d ($840A to $840B).

## Mac regression

Build the [native host](A500.md) and supply a local Kickstart 1.3 ROM.
The runner needs Python and Pillow. Use a fresh output directory.
After the first download, omit `--fetch` to run offline.

```sh
python3 -B benchmarks/sprites000.py /tmp/sprite-refs /tmp/sprite-run \
  --host /path/to/a500 --rom /path/to/kick13.rom --jobs 3 --fetch
```

The manifest pins the [vAmigaTS sprite collection](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Denise/Sprites)
by revision and Git blob ID. The runner boots 24 disks on each of
two PAL profiles, 8362 and 8372A/8373. Each run lasts 520 fields.
The last field must contain sprite DMA and pass the Agnus grant and
stall audit. Full traces are temporary. The report retains the grant
counts, CLXDAT reads, and framebuffer hashes alongside the saved PPMs.

For the 18 collision disks the runner locates the red separators in
the A500 ECS photograph, decodes the sixteen bright and dark bands,
and compares the resulting word with both the guest bars and the
CPU read from $DFF00E. Both profiles use the ECS photo as a common
expectation. The border pair produces $8020 and $8000. These results
alone do not establish exactly which pixel triggers the collision.

The six attachment disks use Mac framebuffer hashes after visual
comparison with the available A500 photos. Only attached6 changed
on this set. The hashes detect regressions in the emulator and do
not measure colour accuracy against a photographed CRT.

The native tests also exercise two appearances of the same sprite
pair on one line, with collision tracking both enabled and disabled,
late ENSP1 writes in both directions, read-to-clear, and late BPU
shutdown. WP62 adds mid-line collision reads as described below.
Subpixel attachment changes and the physical CM5 remain unqualified.
WP63 resolves the [bltint6 discrepancy](Blitter000.md#wp63--startup-under-bitplane-contention).

## WP62 — Mid-line collision reads

Previously a read of CLXDAT ($DFF00E) could miss an overlap that had
already occurred. At line end the renderer could then report that old
overlap after software had cleared the register.

On the stock 68000 path each read now samples the part of the line
between the last read and the current beam position. It combines those
bits with unread collisions from earlier lines, returns the word with
bit 15 set and clears the latch. A second read at the same position
returns $8000. A continuing overlap can set bits again on later pixels.

The read uses the existing display-window, scroll, sprite and CLXCON
logic. During DMA it uses only complete fetch groups already available
from Agnus. It leaves future bus slots, pointers, modulos, the palette
and framebuffer alone. At line end the renderer draws the whole line
and checks collisions only on the remaining pixels. The cursor resets
at the next line. Accelerated AGA retains its previous read behaviour.

### Mac verification

Run the [native A500 host](A500.md) with `--test` or run CTest in its
build directory. The native cases need no Kickstart or test disk.

* Poll before and after two different sprite overlaps on OCS and ECS,
  during both normal and HAM display. Check the DMA pointer during
  the read and after line completion.
* Strobe a manual $8001 word in PAL and NTSC. Read the first match by
  byte, check the second at adjacent beam positions, then execute
  `MOVE.W (A0),D0` against the register on a new line.
* Compare a single end-of-line read with reads on all 227 colour
  clocks. The accumulated bits, bitplane pointer and every output
  pixel must agree in lores, hires, ECS super hires, HAM and dual
  playfield modes. The test changes the palette, scroll and collision
  mask during the line.

The read boundary uses the model's completed colour clocks. The native
tests check consistency with that model. The photographed register
tests above sample once per frame. Establishing the exact propagation
delay on real Denise revisions still requires a hardware timing probe.
