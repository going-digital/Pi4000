# WP50 — 68000 CPU and bus tests on the Mac

This standalone host component is the CPU side of the [PAL A500 host](A500.md).
It does not select a new CPU in the firmware, boot an Amiga or arbitrate
Chip RAM. The accelerated Emu68 paths and the existing ECS setting are
unchanged. No ROM, CM5 or proprietary software is needed.

## Run

Use Apple Clang, Git with sparse checkout, CMake 3.20 or later and Python 3.
Run from the repository root with two absolute paths. Keep them outside
the checkout. The first directory is reusable and the second must be new.

```sh
work=$(mktemp -d)
bash scripts/m68000/test.sh "$work/moira" "$work/run"
```

When the first path is absent the script downloads only the required
directories at a fixed Git revision. An existing checkout must already
contain those directories at the pinned commit. The build uses the MIT
[Moira core and binary reader](https://github.com/dirkwhoffmann/Moira/tree/990e3d574a12bfed5d8c8a7868ca9afb371a2824)
and the corresponding MIT [SingleStepTests/m68000 corpus](https://github.com/dirkwhoffmann/Moira/tree/990e3d574a12bfed5d8c8a7868ca9afb371a2824/Tests/ThirdParty/SingleStepTests/m68000).
The stock kernel links Moira. The reference vectors remain host-only.

* `trace.csv` gives ordered C callbacks for 42 ROM-free sequences.
  Clocks restart at each sequence. Address and data are hexadecimal.
  R and W indicate memory transfers. I marks an interrupt acknowledgement.
  Lanes 2, 1 and 3 mean upper, lower and both. FC and IPL report the
  function code and interrupt input. A fault row denotes an attempted access.
* `results.csv` counts failures in registers and RAM, elapsed clocks,
  ordered transfers and final instruction queue. The categories overlap.
  The runner fails on any mismatch, damaged group or incomplete set.
  Five negative controls independently perturb D0, prefetch, elapsed time,
  bus FC and file length in temporary copies of NOP vectors.
* Rerun one group with `"$work/run/build/vectors00" "$work/moira/Tests/ThirdParty/SingleStepTests/m68000/v1/MOVEM.l.json.bin"`.
  Use `"$work/run/build/bus00" --trace` for just the C sequences.

## Scheduler contract

Use [cpu00.h](../scripts/m68000/cpu00.h) from C. Create one CPU, provide
the vector table on the bus, reset, then step. All callbacks are synchronous
on the emulation thread. The CPU model is M68000 with precise timing,
address errors, bus errors and function codes enabled.

1. Advance the board to the absolute clock given to `advance`. Return the
   current IPL. An instruction can contain several callbacks and internal
   clock intervals. Continue clocking the CPU in STOP. Never advance a second
   time by the returned instruction duration.
2. At each read or write, `wait` can request extra CPU clocks. The host
   advances time, resamples IPL, then calls `access` exactly once. With
   `retry_wait` enabled it checks arbitration again after each delay. Commit
   memory changes there. Reads and writes use physical 24-bit addresses.
   A longword takes two individually timed word transfers. The bus callback
   occurs two clocks into an unstalled transfer. This interface records
   transfer timing, not every electrical signal transition.
3. Return nonzero from a memory access to raise a bus error. Interrupt
   acknowledgements accept waits and sample IPL during a stall. Return
   CPU00_AUTO, CPU00_VECTOR with data set to the vector number,
   CPU00_UNINITIALIZED or CPU00_SPURIOUS. The A500 uses autovectors.
   Acknowledge bus errors select the spurious vector as described in the
   [68000 manual](https://www.nxp.com/docs/en/reference-manual/MC68000UM.pdf#page=98).
   Check cpu00_halted after a double fault. Reset clears the halt.
   A failed reset-vector fetch returns an error at the C boundary.
   `cpu00_seed` supplies registers and both prefetched words for isolated
   tests. It is unsuitable for saving live machine state.

## Mac results and limits

On Apple silicon all 127 groups of 2,500 binary cases passed, including the
full prefetch queue, implemented SR bits, stack pointers, 24-bit PC,
specified memory, FC, lanes, address, data and transaction clock. The
binary format stores the next prefetch address, four bytes ahead except
after a privileged STOP. Address-error cycles without an asserted address
strobe consume time without transferring data.

Only the default vectors00 target selects MAME compatibility to match the
microcoded MAME source of these vectors. This establishes agreement with
that reference. It cannot establish exact behaviour on physical hardware.
The corpus flags TAS and TRAPV as uncertain. The local tests also check
TAS byte read/write spacing and both outcomes of TRAPV in user mode.

| Additional Mac experiment | Result |
|---|---|
| Same binary corpus with upstream DEFAULT behaviour | 6,694 differences, all total clock counts matched |
| DEFAULT register or memory differences | 6,030 cases |
| DEFAULT bus differences | 2,364 across DBcc, JSR and MOVEM |
| Separate older JSON corpus with MAME behaviour | 205,921 differences in 1,000,060 cases |

For the current stock adapter, configure a separate build with `-DSST_REFERENCE=OFF` and
the same `-DMOIRA_DIR`, build vectors00 and run it on all 127 binary files.
The two behaviours differ on post-increment at address errors, fault PCs
and MOVEM read order. See [WP55 and WP56](Reference000.md) for the current hardware comparisons and stock results.

The exploratory [older 680x0 JSON corpus](https://github.com/SingleStepTests/680x0/tree/e0d5ece9670205cc84a0101081837deb446f86a3/68000/v1)
uses instruction PCs directly. Its results are separate from the binary
regression. 178,087 disagreements involved entry to the address-error
handler. For example, ADD.w case 2 expects 54 clocks while the adapter
takes 62. There are also contradictory state expectations. In ASL.b case
1583 a byte operation changes D2 from $CDFB7FBE to $2E5E4304, including
the upper 24 bits. The local byte-shift test checks $CDFB7FF8 instead.
The older corpus remains diagnostic. The remaining differences have not
been adjudicated on silicon.

The C sequences cover reset and failed vector reads, 24-bit rollover,
byte lanes, user/supervisor accesses, prefetched self-modifying code,
branch refill, MOVEM predecrement, data-dependent MULU/DIVU timing,
address and bus error frames, masked interrupts, STOP, acknowledge and
RTE. For MOVE.L from $AB000200 a four-clock wait moved both data reads
from clocks 10/14 to 14/18 and the last prefetch from 18 to 22. The
instruction grew from 20 to 24 clocks. A separate eight-clock wait raised
IPL during the stall.

See [WP51](A500.md) for the PAL memory map, DMA arbitration, CIA clocks
and remaining chipset accuracy limits. Timing of interrupt
acknowledgements and TAS on Amiga memory needs board-level tests. See the [stock CM5 image](StockCM5.md) for bare-metal testing.
