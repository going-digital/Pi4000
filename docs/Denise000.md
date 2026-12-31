# WP60 — Denise bitplane reload and display timing

The stock 68000 OCS/ECS renderer now displays bitplane data written by
the CPU or Copper on lines without bitplane DMA. A write to BPL1DAT
($110, called BPL0DAT in the test sources) strobes the data registers.
The renderer keeps the initial words, replays writes in beam order and
uses separate BPLCON1 phases for the odd and even groups. Each group
samples the plane count when it reloads. The normal display mixer then
handles the resulting pixels. DMA fetches also update the held words.

The horizontal window now tracks the start and stop comparisons as
DIWSTRT, DIWSTOP and DIWHIGH change. A write after a comparison cannot
undo it. Moving a pending comparison behind the beam skips the edge.
When the stop is missed, the next line begins with an open window.
These changes target the stock path. Accelerated AGA retains its
existing window and bitplane handling.

## Reproduce on a Mac

Use the [native host build](A500.md), Python with Pillow, and your own
Kickstart 1.3 ROM. Choose a new output directory for each run. Omit
`--fetch` to use a previously verified collection.

```sh
python3 -B benchmarks/denise000.py /tmp/denise-refs /tmp/denise-run \
  --host /path/to/a500 --rom /path/to/kick13.rom --jobs 3 --fetch
```

The manifest pins twelve disks and twelve A500 ECS photos from
[vAmigaTS Denise](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Denise).
The runner boots each disk for 520 PAL fields on the 8372A/8373 profile,
audits the final field's bus grants and CPU stalls, and saves the raster,
trace, log and results. The photos provide visual references. Automated
checks use sampled guest pixels and trace events.

* **bpl0dat1–4** previously produced no dot pattern. Each disk now has
  fifteen Copper writes to $110 at h=78 and no bitplane grants in the
  captured field. The check compares all 64 output pixels across each
  pattern row. In the equal-scroll tests the first six rows precede
  the horizontal wrap, followed by eight rows with the opposite plane
  selection and a final row with the original selection. The second
  and fourth disks offset the even group by eight lores pixels.
* **diwtim1–4 and diwtim1b–4b** move the stop and start edges in both
  directions. For each disk the runner checks twelve right edges,
  twelve left edges and twelve following-line starts. In the reverse
  sweep the last five missed stops extend the image to the right and
  expose a strip on the left of the following line. The raster checks
  pin the emulator's output coordinates, including clipping and the
  pattern's own pixel spacing.

The native tests exercise CPU writes on both OCS and ECS, held data,
the absence of spurious pointer advances, late window writes, missed
stops and closure on the next line. They also run under sanitizers.

## Limits

The reload phase and window comparison delay are calibrated to these
PAL sweeps. Mixed manual strobes and active DMA on one line, multiple
openings per line, changes of resolution within a manual word and
subpixel ECS timing still need independent coverage. This is a Mac
qualification with simulated CM5 startup. Hardware timing remains open.
WP63 resolves the [bltint6 discrepancy](Blitter000.md#wp63--startup-under-bitplane-contention).
