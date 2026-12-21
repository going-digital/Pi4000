# Emu68 integration for CM4 and CM5

These are selective ports from [Emu68](https://github.com/michalsc/Emu68).
The source revisions below identify the upstream changes for future merges.

* WP40a covers long multiplication and division (7384501, 390e5b6,
  1de1a68), BKPT exception PC (5f6e14d), FTRAPcc decoding (74f8250),
  false floating branches (a531248) and large FMOVECR constants in
  binary64 mode (aa721fa). The CM5 strict extended-precision path keeps
  its own constants and 68060 exception handling.
* WP40b covers fused immediate extension and byte reversal (3908386,
  dc8ff6d), odd instruction addresses (88842d2, 0b8bc56), startup and
  cache invalidation (d964036, 7c457be, d70e62a), zero-length copies
  (0b86229) and translation capacity (422a50b, 0c7ae14, 96ce7dd).

The identity translator uses one aligned 32 KiB staging buffer. It assumes
a single writer. It reserves 16 KiB for the last instruction and epilogue,
accounts for deferred exits separately and copies the completed block into
a cache allocation rounded to 64 bytes. An emitter exceeding the hard limit
traps before writing beyond the buffer. The CM5 MMU single-step path keeps
its existing slots.

Upstream interpreter trace dispatch (f5d47c2, 3e3ef38) depends on an
interpreter absent here. Status register writes already terminate the
relevant blocks. CM5 retains its own 68060 trace delivery. This work does
not implement a new 68040 trace interpreter, exit chaining or PPC changes.

## Mac checks

Run the matching scripts/test-cm4-perf.sh or scripts/test-cm5-perf.sh
from the repository root. Both include the standalone verifier and copy
tests. For native translated 68040 cases on Apple Silicon with clang and
vasmm68k_mot, pass the paired CM5 checkout as the harness source.

    bash scripts/test-emu68-upstream.sh /path/to/cm5

The machine sources come from the current checkout. The harness, opcode
fixtures and fallback frame header come from CM5. This also exercises the
CM4 exception stack alignment and FPIAR transfers. On CM5 use
bash scripts/test-m68060.sh for the additional 060 and precision cases.

Before deployment, check boot, self-modifying demo code and sustained JIT
cache pressure on each board. Host tests cannot establish hardware timing.

## WP40c — bounded exit chaining

Inspired by [088b342](https://github.com/michalsc/Emu68/commit/088b342)
and [95c1836](https://github.com/michalsc/Emu68/commit/95c1836).
Build with `EMU68_CHAIN=ON PI=4 bash scripts/build-kernel.sh` on cm4
or `EMU68_CHAIN=ON PI=5 bash scripts/build-kernel.sh` on cm5. Omit
EMU68_CHAIN for the baseline. Select the CM5 CPU mode separately.

After synchronising guest state, Bcc, DBcc, FBcc, FDBcc side exits and
ordinary block boundaries can jump directly to a validated translation.
Computed jumps, exception exits and existing inner-loop handling are unchanged.
The CPU owns a 256-entry table keyed by the full guest PC. The index folds
higher bits to avoid systematic conflicts at 512-byte intervals. Entries
live outside executable memory. Each eligible exit adds 104 bytes of A64
code. The extra code can increase cache pressure and shorten translations.

Only the cached identity dispatcher publishes entries. The CM5 Chip RAM
check stays in force. MMU single steps, tracing, throttling and uncached
dispatch bypass chaining. Each hop checks pending interrupts, the frame
request, x12 and a budget of eight hops before returning to the main loop.
A hit updates LastPC and x12 together. Eviction or failed verification
drops the indexed entry. A full LRU invalidation clears all links.

### Apple Silicon measurements

Run `bash scripts/test-emu68-chain.sh` or the matching platform perf script.
The CM5 script also tests the strict 060 layout. The harness assembles the
kernel emitter's instructions with w9 standing in for Darwin's reserved
w18 and compares them with the production LRU lookup in a minimal dispatcher.
It checks the return PC, entry register, block count, arithmetic work and
fallback conditions. Each cell gives median nanoseconds per synthetic block
over nine samples of 1,800,000 blocks, with baseline followed by chaining.

| Mac build | Eight warm targets | Warm plus 16 dependent adds | Two colliding targets |
| --- | ---: | ---: | ---: |
| CM4 | 3.078 → 1.254 | 2.752 → 2.256 | 2.385 → 2.861 |
| CM5 040 | 3.073 → 1.245 | 2.977 → 2.405 | 2.449 → 3.185 |
| CM5 strict 060 | 2.993 → 1.243 | 2.758 → 2.215 | 2.406 → 2.851 |

These timings isolate dispatch on the Mac. The hosted AmigaDOS tests use
their own dispatcher. Keep the feature opt-in until board comparisons cover
ADoom, demo playback including State of the Art, throttling, interrupts,
self-modifying code and a sustained cache-pressure run with both settings.
