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

## WP40d — two-way exit cache

The WP40c figures above describe the original direct-mapped cache. The
current build uses the same EMU68_CHAIN switch and the same 4 KiB target
table. Each of 128 sets contains two full guest PC tags and two ARM entry
points. On a first-way miss the emitted code checks the second tag. Both
paths share the null-entry guard, hop limit and LastPC update. The second
probe adds four A64 instructions per eligible exit (120 extra bytes in
total compared with a plain return).

Dropping an entry preserves the other target. Republishing an existing PC
updates its pointer immediately. On a third distinct PC the older entry
is replaced. The next 15 new conflicting publications use normal dispatch
without evicting either resident. The following conflict can replace an
entry again. This countdown is per set and resets on invalidation of a
resident. Hits on a chained exit never need to write replacement metadata.

The Mac tests run emitted A64 lookups against every set, including high
guest addresses, removal of either way, stale entry rejection and recovery
after the hot targets change. The collision loops use addresses 514 bytes
apart so all targets in the loop map to one set. LRU dispatch uses separate
ways where necessary so its own cache can still hold every target.

### WP40d Mac measurements

The table shows median nanoseconds per block from three runs of the
nine-sample harness, with the other tests and builds finished. Each pair
shows the LRU baseline followed by chaining. The WP40c comparison uses
the cm5 c2d64a3 emitter and the same synthetic loops.

| Workload | WP40c 040 | WP40d CM4 | WP40d CM5 040 | WP40d CM5 strict 060 |
| --- | ---: | ---: | ---: | ---: |
| Warm | 3.066 → 1.255 | 3.044 → 1.222 | 3.026 → 1.249 | 3.036 → 1.216 |
| Arithmetic | 2.754 → 2.244 | 2.745 → 2.235 | 2.787 → 2.261 | 2.769 → 2.225 |
| Two targets in one set | 2.409 → 3.155 | 2.407 → 1.226 | 2.404 → 1.227 | 2.386 → 1.230 |
| Three | 3.015 → 3.268 | 3.037 → 2.002 | 3.049 → 2.023 | 3.008 → 2.030 |
| Four | 3.017 → 3.159 | 2.990 → 2.352 | 3.045 → 2.382 | 3.049 → 2.319 |
| Eight | 3.341 → 3.847 | 3.162 → 3.636 | 3.191 → 3.662 | 3.144 → 3.685 |

Immediate replacement caused all 1,800,000 blocks to return to dispatch
for three or more conflicting targets. A 15-miss hold reduced this to
626,087 returns with three targets and 929,032 with four. Longer holds
gave diminishing gains and took longer to admit new code. A prototype
that temporarily bypassed chaining after repeated misses added overhead
on warm loops and did not reliably improve the eight-target case.

Eight conflicting targets still cost 15–17% more than the LRU baseline
on this Mac. Chaining remains opt-in pending hardware workload tests.

## WP40e — skew-associative exit chaining

The current opt-in implementation keeps the 4 KiB target table and
eight-hop limit. The two columns now have independent indices. A primary
hit skips all secondary index calculations. On a tag mismatch, the
alternate index folds the full even guest PC into seven bits. This avoids
the 128 KiB aliases seen with the prototype's two short shifts. The emitted
A64 code adds five instructions over WP40d, giving 140 bytes per eligible
exit beyond a plain return. Both hits still require a full PC match and a
non-null entry.

When both candidate slots are full, the dispatcher tries to move one
resident to its other slot if free. It never follows a chain of moves.
If neither resident can move, the WP40d hold limits replacements to one
per 16 conflicting publications at that primary index. Refreshes always
update the existing copy, even when a primary has become free. Removing
a target checks both indices and leaves unrelated neighbours in place.

### Mac checks

Run `bash scripts/test-emu68-chain.sh` on Apple Silicon. On cm5 also run
`bash scripts/test-emu68-chain.sh -DCM5_68060 -DCM5_STRICT_FP`. Both are
part of the respective platform performance suites. The tests exercise the
emitted lookup across all indices, both relocation paths and 32,768 seeded
updates, drops and flushes. They check that every retained entry points at
the current translation and that no PC appears in both columns.

Three eight-target loops distinguish different types of contention.

* The original 514-byte stride shares a primary index.
* The high-address loop uses four 128 KiB steps with two targets 256 bytes
  apart per step. These shared both indices in the first prototype.
* A deliberately constructed set shares both final indices. It exercises
  the bounded replacement policy even when relocation cannot help.

### WP40e dispatch measurements

Median nanoseconds per synthetic block from three runs of nine samples
after other builds and tests finished. Each pair shows LRU followed by
chaining. The WP40d column uses the be03b87 emitter with the same loops.

| Workload | WP40d 040 | WP40e CM4 | WP40e CM5 040 | WP40e CM5 strict 060 |
| --- | ---: | ---: | ---: | ---: |
| Warm | 2.991 → 1.247 | 3.028 → 1.221 | 3.003 → 1.210 | 3.094 → 1.248 |
| Arithmetic | 2.755 → 2.222 | 2.775 → 2.239 | 2.778 → 2.234 | 2.807 → 2.243 |
| Two targets | 2.369 → 1.230 | 2.420 → 1.250 | 2.403 → 1.249 | 2.434 → 1.269 |
| Three targets | 2.997 → 1.989 | 3.026 → 1.251 | 2.988 → 1.237 | 3.026 → 1.265 |
| Four targets | 3.001 → 2.334 | 3.035 → 1.307 | 3.017 → 1.306 | 3.046 → 1.336 |
| Eight targets | 3.321 → 3.668 | 3.175 → 1.402 | 3.143 → 1.398 | 3.208 → 1.417 |
| High addresses | 2.942 → 3.690 | 2.987 → 1.393 | 3.019 → 1.399 | 3.111 → 1.412 |
| Both indices | 3.023 → 3.298 | 3.016 → 3.597 | 3.018 → 3.610 | 3.070 → 3.671 |

The first two eight-target loops now need only 200,000 dispatcher calls
for 1,800,000 blocks. The deliberately conflicting pair of indices still
requires about 1.37 million calls. It costs 19–20% over LRU on this Mac,
with the extra secondary lookup making this case slower than WP40d.
Keep chaining opt-in until the board tests described above are complete.

## WP40f — overflow cache for double collisions

The default build keeps chaining off. Enable it with `EMU68_CHAIN=ON`
to use all three lookups. A hit in either WP40e column skips the overflow
lookup. On a double miss, the emitter folds a higher part of the PC into
the low halfword index and checks one of 16 overflow entries. It compares
the full guest PC before reusing an entry. The null check, hop budget,
interrupt and frame guards, and LastPC update are shared by all hits.

The overflow table takes 256 bytes in addition to the 4 KiB target table.
The final index uses one extra XOR compared with the low-bit prototype so
32-byte-aligned targets can use different entries. Each eligible exit grows
by seven A64 instructions over WP40e (168 bytes beyond a plain return).
The Mac layout experiment compared inline probes with placing one or both
fallback probes after the return. Inline gave the lowest median warm-loop
time in that comparison.

Only the regular dispatcher publishes targets. After checking for an
existing copy in all three locations, it tries a free primary or secondary,
then a single relocation, before consuming an overflow slot. If all choices
collide, the existing per-primary hold still limits replacement. When the
displaced alternate belongs in the same overflow slot it can replace that
resident, so a repeated triple conflict can cycle through all three slots.

### Mac regression coverage

The platform performance scripts run the emitted A64 tests on Apple
Silicon. They now exercise every overflow slot both separately and fully
populated, pointer refresh after the original slots become free, invalidation,
interrupts, frame changes, complete flushes and triple-conflict replacement.
The 32,768-operation test checks for stale or duplicate pointers across
all three locations. The new aligned loop defeats the prototype's low-bit
index. The triple loop deliberately maps eight PCs to one slot in each of
the three tables.

### WP40f dispatch measurements

Median nanoseconds per synthetic block from five runs of nine samples each
on Apple Silicon. Each pair shows LRU followed by chaining. The WP40e
column uses the 71a6e5c emitter with the same test loops. Tests ran after
the builds and hosted AmigaDOS regressions finished.

| Workload | WP40e 040 | WP40f CM4 | WP40f CM5 040 | WP40f CM5 strict 060 |
| --- | ---: | ---: | ---: | ---: |
| Warm | 2.999 → 1.225 | 2.994 → 1.239 | 3.004 → 1.240 | 3.019 → 1.246 |
| Arithmetic | 2.761 → 2.211 | 2.747 → 2.219 | 2.755 → 2.224 | 2.742 → 2.228 |
| Two targets | 2.394 → 1.251 | 2.400 → 1.239 | 2.369 → 1.243 | 2.375 → 1.245 |
| Three targets | 3.010 → 1.238 | 2.998 → 1.235 | 2.996 → 1.231 | 2.993 → 1.226 |
| Four targets | 3.000 → 1.286 | 3.000 → 1.329 | 2.993 → 1.328 | 2.989 → 1.323 |
| Eight targets | 3.158 → 1.382 | 3.180 → 1.377 | 3.169 → 1.385 | 3.149 → 1.391 |
| High addresses | 2.840 → 1.359 | 2.808 → 1.406 | 2.835 → 1.416 | 2.866 → 1.409 |
| Double collision | 3.021 → 3.564 | 3.006 → 1.506 | 3.055 → 1.492 | 2.999 → 1.490 |
| Aligned double collision | 3.000 → 3.571 | 3.003 → 1.499 | 3.035 → 1.496 | 2.997 → 1.507 |
| Triple collision | 3.002 → 3.546 | 3.002 → 3.536 | 2.985 → 3.532 | 3.010 → 3.535 |

The CM5 040 warm median increased by 0.015 ns (1.2%) from WP40e.
The two double-collision cases now take about half the time of LRU alone.
Deliberate triple collisions still cost 17–18% over LRU. These tests
isolate dispatch on the Mac. Keep the feature opt-in until board testing
measures real workloads, including the effect of larger generated blocks.
