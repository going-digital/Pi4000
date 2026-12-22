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

Add `--strict` to fail on any measured photo difference. The normal run
reports the known bltint6 pattern, rejects a different mismatch and
accepts a full match. Both modes save results.json before the final
comparison. Traces and screenshots are from PAL ECS field 520.

## Results and limits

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
to stall and bltint7 to select the wrong handler. The precise interrupt
sampling boundary under bitplane contention remains open.

The timing9 bars moved after the completion change. Its hash tracks
the revised emulator output. Individual bar endpoints still differ
from the photograph. The other 21 screen hashes held, including the
final State of the Art card. Physical CM5 and original Amiga bus timing
remain unverified.
