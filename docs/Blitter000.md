# WP59 — Stock blitter completion and interrupts

## Timing model

On the stock OCS/ECS path BBUSY clears and the Copper is notified at
the end of the main operation. An area blit with D enabled still needs
one available idle slot followed by a destination write. The address and
word are latched separately so that loading another blit cannot corrupt
the pending transfer. DMA suspension can postpone that write. A line
blit finishes on the last pixel phase and has no separate final write.
When B is enabled in line mode the texture fetch precedes C and advances
by signed BLTBMOD. The accelerated AGA path keeps its previous model.

The completion request reaches Paula three colour clocks later, even
when DMA is paused. A rising blitter interrupt then uses the stock
adapter's four-clock INTREQ propagation delay to the 68000 pins. These
are model timings. See [WinUAE's completion and interrupt logic](https://github.com/tonioni/WinUAE/blob/master/blitter.cpp#L384-L407)
and [line texture read](https://github.com/tonioni/WinUAE/blob/master/blitter.cpp#L639-L650)
for the implementation references.

## Reproduce on the Mac

Use the [stock host](A500.md), Pillow and an unmodified Kickstart 1.3.
The [manifest](../benchmarks/blitter000.json) pins 48 disks and the
associated A500 ECS photographs from [vAmigaTS](https://github.com/dirkwhoffmann/vAmigaTS/tree/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus/Blitter).
Choose a new output directory. Omit `--fetch` to reuse a populated cache.

```sh
ctest --test-dir "$build" --output-on-failure
python3 -B -m unittest discover -s benchmarks
python3 -B benchmarks/blitter000.py "$cache" "$out" --fetch \
    --host "$build/a500" --rom "$ROM" --jobs 3
```

Any measured photo difference now fails the run. The runner still accepts
`--strict` for existing scripts. It saves results.json before comparing
the photo features. Traces and screenshots are from PAL ECS field 520.

## WP59 results and limits

| Group | Checks | Mac result |
| --- | --- | --- |
| 17 bbusy | Channel counts for area, fill and line modes | 17 passed |
| 8 timing and 8 irqtim | 315 words per enabled channel | 16 passed |
| 8 fill | Outline versus filled area in the lower pattern | 8 matched |
| 7 bltint | 35 starts and 36 level 3 acknowledgements per field | 7 passed |
| Same 7 bltint | Red and green handler bands in the first five groups | 6 matched |

All 48 runs passed the [field audit](AgnusDMA.md). The timing and
bbusy rows check transfer counts only. The fill classification does
not verify every pixel. Native tests also cover all 16 channel masks,
descending fill, line texture DMA, delayed writes across BLTSIZE,
interrupt delivery during suspension and CPU access before the final D.

Previously bltint1, 3, 4 and 5 entered Kickstart error handling. In
bltint1 the CPU read $DFF006 as the level 3 handler address before
the test had redirected the vector. All seven now reach the test loop.
The bltint6 photo shows R, R, R, RGR, G. The guest shows R, R, GR, G, G.
A one-clock shorter pin delay matched bltint6 but caused bltint1 and 5
to stall and bltint7 to select the wrong handler. WP63 addresses this
discrepancy at blitter startup.

The timing9 bars moved after the completion change. Its hash tracks
the revised emulator output. Individual bar endpoints still differ
from the photograph. The other 21 screen hashes held, including the
final State of the Art card. Physical CM5 and original Amiga bus timing
remain unverified.

## WP63 — Startup under bitplane contention

The [bltint6 test](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus/Blitter/bltint/bltint6/bltint6.s)
starts a one-word blit with all channels disabled. The CPU executes five
NOPs and redirects the level 3 vector. Red and green identify which
handler ran. Each group changes the number of planes and sweeps five
starting positions.

On field 520, line 113, the CPU write to BLTSIZE completes at horizontal
position 127. Bitplane fetches occupy slots 127 and 131. Previously the
blit waited at both slots, and the level 3 pin transition arrived at
140. The stock model now lets the first internal startup clock overlap
slot 127. The two idle phases finish before slot 131 and the transition
arrives at 138. The interrupt request and CPU pin delays are unchanged.

This overlap applies to the latched two-idle area schedule with no
pending destination. The bitplane retains the bus. The second startup
clock and later phases still wait for free slots. Transfer channels,
line mode, pending D writes and accelerated AGA keep their earlier model.

The native tests exercise six launch conditions each on OCS and ECS.
They also check that all fifteen nonempty channel masks and a line
blit wait behind the bitplane fetch. The Mac regression matched the
first five groups on all seven interrupt disks, including R, R, R,
RGR, G on bltint6. The previous exception for this case is removed.

Six blitter frame hashes changed relative to WP62, covering bbusy0,
timing0, irqtim0, bltint2, bltint3 and bltint6. Only bltint6 changed
the classified handler sequence. The 48 field audits verify bus
accounting. Individual timing-bar endpoints and the exact internal
hardware mechanism remain unverified. The timing rule is inferred
from A500 photographs and emulator traces.

## WP64 — Copper blitter timing

On the Mac, both edges matched for **840 of 840 bars**, up from
445 on WP63. The eight ECS timing disks cover channel masks 0, 1, 2,
3, 5, 7, 9 and 15. Each disk draws 15 bars for each bitplane count
from zero through six. The runner checks both edges of every bar and
stores the measured pairs and any mismatched row indices in results.json.

The [test program](https://github.com/dirkwhoffmann/vAmigaTS/blob/119af0adc097a93ce5b6d3bfd30f72efd44f0fa8/Agnus/Blitter/timing/timing.i)
draws a ruler above each group. The runner measures 19 intervals
between 20 marks in each photograph, with four Copper slots per
interval. It rounds each edge relative to the first mark to the
nearest slot. In the raster, the origin is x=88 and one slot spans
eight hires pixels (two colour clocks). Gaps and off-grid raster
edges fail the check. This comparison cannot establish sub-slot
timing or the exact internal hardware mechanism.

In stock OCS and ECS emulation a Copper BLTSIZE write now holds
startup through the MOVE and the next colour clock. An earlier
pending destination write can drain during this time. The WP63
channel-free startup overlap applies only to CPU launches.
A blitter-dependent Copper WAIT samples busy from the preceding
clock. Native tests check the final write and the following colour
change with zero, two and four planes on both chipsets.

The OCS and ECS timing9 rasters agreed and the pinned timing9 hash
was updated. All 22 pinned frames passed. The eight irqtim frames
also changed and passed the DMA count checks. Their interrupt bar
edges remain unverified. The ECS waitblt1 frame retained the expected
three blue bands. The changed ECS dmaoff1 frame has trace coverage
only. These results are from the Mac host, without a physical CM5.
