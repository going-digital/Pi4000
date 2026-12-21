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
