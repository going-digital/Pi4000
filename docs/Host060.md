# Emu68 on Apple silicon

This headless regression host runs trusted test inputs only. It executes
generated native code in the Mac process. Use Apple silicon macOS, Clang
with C23 support, Python 3 and vasmm68k_mot. Run from the repository root.

```sh
bash scripts/m68060/test-host.sh
```

The default test needs no OS images. It assembles the supervisor body of
[Reference060](Reference060.md), starts it in RAM with translation off,
and checks 17 functional words against the patched Copperline fixture.
PCR, CACR and TC are printed separately. The measured run used 614 steps
and published 73 translations.

## Optional boot regressions

Use a private 512 KiB Kickstart 46.143 ROM. For the second test also
install amitools (xdftool) and point M68060_SYSTEM at the Workbench
3.1.4 tree containing C and Libs. The script makes a disposable 880 KiB
FFS floppy in a temporary directory, mounts it write-protected and runs
LoadWB without SetPatch. No files are changed in the source tree.

```sh
M68060_ROM="$ROM" bash scripts/m68060/test-host.sh
M68060_ROM="$ROM" M68060_SYSTEM="$WORKBENCH" bash scripts/m68060/test-host.sh
```

The script compares SHA-256 hashes of entire PPM files against visually
inspected captures. The test deliberately depends on these OS versions
and disk contents. A different font, ROM or desktop can change the hash.
To inspect another setup use a new output filename for each run.

```sh
out=$(mktemp -d)
bash scripts/m68060/build-host.sh "$out"
"$out/host" ref "$out/ref.bin" > "$out/Emu68.txt"
"$out/host" rom "$ROM" "$out/kick.ppm" 310
"$out/host" rom "$ROM" "$out/desktop.ppm" 1100 "$ADF"
```

| Capture | PAL frame | Interrupts | STOP wakes | Observed |
| --- | ---: | ---: | ---: | --- |
| Kickstart | 310 | 354 | 41 | Boing ball and floppy prompt |
| Workbench | 1100 | 1782 | 1719 | Desktop with Ram Disk and MacTest |

WP22 uses the kernel's instruction-specific status masks. The old host
cleared X on CLR and MOVEQ, changing execution through subsequent ADDX
instructions. WP49 models a connected, empty DF0. This changes the
animation phase at frame 310, so the table and Kickstart hash use the
new capture. The Workbench checkpoint and image hash are unchanged.

The CLI accepts 1 to 10000 frames. A successful ROM run requires a wake
from STOP and reaching the target frame. Only the regression script checks
the image. TRACE=1 prints guest instructions and can generate large logs.

## Scope

The host links Emu68's AArch64 instruction emitters, strict FP, MMU and
exception runtime with Pi4000's AGA core. It revalidates instruction bytes
on dispatch, defaults to one instruction per MAP_JIT translation and
routes memory operations through the MMU gateway. The host handles Bcc,
BSR, DBcc and STOP scheduling. The memory map includes 2 MiB chip RAM and
by default 16 MiB of Fast RAM at 0x08000000. The output doubles each scanline for display.

CIA timing is approximate, blits complete immediately and a scheduler tick
is independent of actual instruction cost. There is no interactive input,
audio output, persistent storage or CM5 peripheral model. The suite can inject a warm reset between boots.
Unsupported helpers may terminate the process. The separate AmigaDOS matrix below exercises MMULib startup. These results establish a boot path and repeatable
regression targets. CM5 timing, kernel-specific linking and physical
68060 behaviour still require separate validation.

## WP20 — Linked native blocks

Run `bash scripts/m68060/test-host.sh` for the disk-free fixture. To check
complete boots, build the host and supply the inputs described below.

```sh
python3 -B benchmarks/host060.py "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" \
    work/paired-results --verify-blocks --regressions --jobs 4
```

Each case boots the same temporary disk twice. In the first run,
`M68060_BLOCKS=verify` executes each eligible region as native code,
then replays the original instructions individually from the same
checkpoint. Compare the architectural CPU bytes after every region.
The second boot runs entirely in single-step mode. Require identical
AmigaDOS reports, final frame, PC, scheduler ticks, IRQ and STOP wake
counts. Both modes expose single-step publication counts to the guest
during this comparison. Counting the extra verification code changed the
decimal formatting time in TheA1200Info and moved a STOP wake by one in
fixed-switch. Region counters appear separately in results.json.

For a single run use `M68060_BLOCKS=1` to skip replay. TRACE disables
regions. The [Mac harness](../scripts/m68060/host-blocks.h) uses Emu68's
AArch64 instruction emitters with PC coalescing and a separate region
cache. It groups register-only longword moves, arithmetic, logic and
comparisons, up to five instructions depending on the next CIA or AGA
deadline. Four or five instructions give two independently emitted
blocks joined by an AArch64 branch. Every entry validates both halves
against current physical RAM or ROM bytes. A region never spans a 4 KiB
boundary. Trace, active store retries, memory and trapping operations
retain precise single-instruction handling during normal boots.

The [standalone tests](../scripts/m68060/block-tests.h) also link a
prefix directly to TRAP and to a protected split store. For those tests
the single-step prefix supplies the terminal rollback checkpoint. They
exercise a changed link target, four IRQ boundaries, stack frames and
RTE, plus 4,096 seeded sequences on each page size. This is a bounded
host linker. The kernel's identity JIT, executable aliases, async IRQs
and physical cache maintenance still need CM5 testing. The kernel MMU
dispatcher continues to execute one instruction at a time.

## AmigaDOS and MMULib regression matrix

Supply the original Kickstart 46.143 ROM, the clean Workbench 3.1.4
directory and MMULib's Libs directory. Use the versions and tools in
[68060.md](68060.md). The runner needs a new results directory.

```sh
hostdir=$(mktemp -d)
bash scripts/m68060/build-host.sh "$hostdir"
python3 -B benchmarks/host060.py "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" work/host060-results --jobs 4
```

For a focused rerun append --case fixed or repeat --case for a selection.
Each boot gets its own temporary ROM copy and read-only FFS floppy.
The scripts use RAM for T and output files. A guest command reads each
result and writes a framed record to the host at $DFF1FE. Forbid protects
only the record transfer, with DOS file I/O outside the critical section.
Only the suite command enables this byte port. Each run retains a 900-frame
snapshot, host log and result.json. The combined results.json contains all
guest reports. An incomplete boot, missing mandatory field, duplicate or
malformed record, nonzero required status or host failure fails the run.

The default runs 19 boots using the supplied Kickstart byte for byte and
original MMULib files. Start with a clean Workbench. SetPatch installs CPU
support before Workbench starts. The direct-open case is a separate probe.
Each report records `rom_profile`, `rom_sha256` and `adapted_library`.

| Default cases | Boots | Purpose |
| --- | ---: | --- |
| cpu, setpatch, loader | 3 | Direct open, SetPatch and optional 680x0.library |
| fixed, fixed-loader, fixed-switch, fixed-pair | 4 | Repeated handlers and one- and two-task floating-point checks |
| pkg-* | 12 | CAS2, CHK2, transcendental functions, decimal, tiny values, range, underflow, nested DFP retry, packed fractions, signed range, NaN payloads and recovery across Delay |

Append `--regressions` to include all 40 historical controls. Select one
with e.g. `--case adapted-fixed-pair` or `--case early-fixed-pair`.

| Additional cases | Boots | ROM and support |
| --- | ---: | --- |
| adapted-* | 19 | Task-switch changes with the original FPU probe and stock libraries |
| early-fixed* and early-pkg-* | 16 | Early FPU detection, task-switch changes and adapted CPU library |
| baseline, traps, bare-switch, bare-pair, mmu | 5 | Early ROM with no CPU library, including an isolated mmu.library open |

All 59 passed on Apple silicon. In the original ROM fixed case, Exec
AttnFlags changed from $000F to $80FF. The resident versions were
68060.library 47.2 and mmu.library 47.12. CheckCore, Check060, CheckDFP,
CheckRound and CheckVectors returned zero. The 17 functional Reference060
fields matched the Copperline fixture. Without CPU support the original
ROM failed a separate two-task FP2 preservation check (both returned 22).
Keep SetPatch and the libraries in the normal boot. Physical 060 and CM5
validation remain separate.

### TheA1200Info

The matrix runs the [AmigaDOS command](../tools/thea1200info/README.md)
and the original C:CPU in every boot. It compares the new command's fields
with CheckID and, where available, Reference060. The stock profile must
still show 68882 in C:CPU. TheA1200Info identifies the integrated 68060
and lists the two compatibility flags separately. The early profile reports
68040/060-FPU ($80CF) instead.

### Findings

* The software handler fetched the preceding FMOVE when FPIAR was only
  recorded in translator state. Format-2 FP traps now update the live
  register before advancing PC. The native test seeds a stale address.
* The Mac translator now relocates the alternate FBcc exit. Strict
  dispatch emits only the necessary trap paths for precision operations
  intercepted by DFP or pending exceptions.
* MMULib's page-fault self-test returned $F00DF00D in place of $DEADF00D.
  Its handler interpreted the transfer as a word, disabled translation
  and later took a bad return in the CAS2 handler. The runtime uses the
  bus size codes expected by MMULib and the comparison emulator (00 long,
  01 byte, 10 word). These differ from the SIZE table in
  [MC68060UM section 8.4.4.3](https://www.nxp.com/docs/en/data-sheet/MC68060UM.pdf#page=255).
  The Mac tests exercise all three encodings and verify TC remains enabled.
  Confirm the stacked fault words on silicon before claiming exact agreement.

## WP25 — Warm resets and Workbench soak

Use the stock inputs from the matrix above and a fresh output directory.
The disk-free host test also exercises reset with nonzero MMU state,
a halted CPU, stale code pointers and sentinel bytes in both RAM banks.

```sh
bash scripts/m68060/build-host.sh "$hostdir"
python3 -B benchmarks/test_workloads060.py
M68060_BLOCKS=verify python3 -B benchmarks/workloads060.py \
    "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" work/soak060 soak --boots 32
```

The first boot is cold. At each subsequent frame boundary selected by
`--frames` (default 1,200 PAL frames per boot), the host injects the machine
reset that follows Ctrl-Amiga-Amiga. It preserves Chip RAM, Fast RAM and
the mounted read-only floppy. It reinitialises AGA, CIAs, CPU, MMU and
translation caches and reads the reset vectors from the ROM overlay.
This exercises the Mac model. The actual keyboard chord, CM5 reset
handler and USB input still need hardware testing.

Each boot checks the initial PCR and absence of resident support libraries,
runs SetPatch, checks the 68060 and MMU library versions and translation
state, starts Workbench, and runs the following probes.

* Allocate 64 KiB of Fast RAM, write four address-dependent patterns,
  yield between each write and verification pass, then free the block.
* Exercise exception vectors and traps, launch an asynchronous FP task
  and verify both tasks' FP2 values across 32 yields each.
* Close the CLI and compare every desktop to the first frame capture.
  Also verify the final PPM against a visually checked Workbench hash.

The runner checks every boot's framed reports separately. Failures include
missing or repeated markers, a spontaneous reset, a missing STOP wake,
a changed desktop and a process timeout. Inspect `host.log`, `reports`,
`results.json` and `frame.ppm` in the output folder. A fatal host error
can leave only the log and partial reports. For unattended runs raise
`--boots` up to 10,000. Only one framebuffer is saved. Guest reports grow
linearly. The documented 32-boot check is a bounded stress run.

## WP24 — Application compatibility

Use the [benchmark staging instructions](../benchmarks/README.md) and
the same MMULib archive used to prepare the local library folder. The
tools case uses the `lha` command. Use Python 3.11 or later.

```sh
bench=work/bench/stage/BenchBoot/Bench
python3 -B benchmarks/workloads060.py "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" \
    work/tools060 tools --archive /path/to/MMULib.lha
for app in sysinfo aibb doom; do
    python3 -B benchmarks/workloads060.py "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" \
        "work/${app}060" "$app" --bench "$bench"
done
```

| Guest | Mac result and scope |
| --- | --- |
| MMULib FPU | Identified 68060 with 680x0.library present |
| MuScan | Identified 68060 MMU, 4 KiB pages and copy-back Fast RAM |
| SysInfo 4.4 | Main window matched the reference. CPU and MMU showed 68060. The FPU field showed 68881+68882 with the compatibility flags set. |
| AIBB 6.5 | Main window with first-run preferences notice matched the reference using `-c0 -f0 -m0` |
| ADoom 1.4.1 | Shareware DEMO3 completed 2,134 gametics in 19,641 realtics, reporting 3.8 fps |

The two GUI checks compare whole frames at 1,200 frames. They do not
press benchmark buttons. AIBB's default hardware evaluation reset the
guest. A trace with its 040 settings showed opcode $F568 (PTEST) followed
by vector 4. Keep strict 060 illegal instruction handling. The workaround
selects AIBB's 68000/no-FPU/no-MMU profile only inside the application.
No 060 performance conclusion can be drawn from that profile.

ADoom needs more space than the floppy holds. Before SetPatch the guest
copies a size-prefixed, read-only WAD from the host test aperture at
$40000000 to RAM:doom1.wad. The runner checks the staged port and WAD
hashes. The staged port redirects its error stream to RAM:PB-Doom.err.
Even success exits through I_Error, so the runner requires a complete
timedemo line with the expected game length. The harness stops on the
guest completion byte or after 59,000 frames. The measured rate reflects
synthetic scheduling in this Mac harness. Measure CM5 throughput separately.

## WP35 — Scheduled DMA and interrupts

Run `bash scripts/m68060/test-host.sh` on Apple silicon. No guest files
are needed for the scheduled tests. A looping 68k program runs while the
Copper waits for a beam position and launches an A-to-D blit into one
of four MOVEQ opcodes. DF0 DMA independently overwrites the low word of
a MOVE.L immediate with a synthetic MFM preamble. A one-shot CIA-A timer
expires near either DMA interrupt. The fixture acknowledges each source
and guest RTE resumes the loop.

The [runner](../scripts/m68060/scheduled-tests.h) sweeps the 40 phase
alignments of the five-cycle CIA and eight-cycle AGA clocks on both
4 KiB and 8 KiB pages. Every linked dispatch is compared at the same
cycle with the preceding single-step run. Checks include PC, SR, A7,
the return PC during interrupt entry, D0–D4, code bytes, timer, beam
and interrupt history. Each run must take all three interrupts and use
both patched values. The host schedules events on one thread and uses
immediate blits at Copper launch. Physical concurrent DMA and ARM cache
visibility still require board tests.

## WP36 — AmigaDOS applications

Use the same host, unmodified ROM, clean Workbench and stock libraries
as WP24. The commands below download only missing Aminet archives into
a local cache. Remove `--fetch` for offline runs. The runner checks each
archive against [pinned SHA-256 values](../benchmarks/apps060.py) before
reading named members. A mismatch stops the run. Use a fresh output
directory for each run. The original programs and libraries stay local.

```sh
export M68060_BLOCKS=verify
mkdir -p work/wp36
wp36() {
    python3 -B benchmarks/workloads060.py "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" \
        "work/wp36/$1-$2" "$1" --frames "$2" --corpus work/aminet --fetch
}
for app in mycpu lha unrar sox pov; do wp36 "$app" 1200 || exit 1; done
for frame in 1200 2200 3500; do wp36 kublai "$frame" || exit 1; done
```

| Workload | Required result |
| --- | --- |
| [MyCpu060](https://aminet.net/package/util/misc/MyCpu060) | Extended report identifies the 68060MC and agrees on PCR and TC |
| [LhA 2.15](https://aminet.net/package/util/arc/lha) | 68040+ executable creates, tests and extracts an archive in RAM. All 736 bytes match |
| [UnRAR 2.50](https://aminet.net/package/util/arc/UnRAR250-060) | 060 executable with [ixemul 48.2](https://aminet.net/package/util/libs/ixemul48.2-060) extracts a generated store-only RAR member with identical bytes |
| [AmiSOX 3.3](https://aminet.net/package/mus/edit/AmiSOX33) | 020/881 build reverses 352 signed 8-bit samples exactly |
| [POV-Ray 3.02c](https://aminet.net/package/gfx/3d/POVAm060) | 060 build renders a lit sphere. The entire 978-byte 20×16 TGA matches the single-step reference |
| [Kublai](https://aminet.net/package/demo/aga/FocusDesign-Kublai) | AGA 060 intro matches three distinct whole-frame hashes without an early exit |

The HEX reporter transfers binary files shorter than 1,024 bytes without
confusing sample or pixel values with report delimiters. POV-Ray uses
the read-only payload mechanism to copy its executable into RAM before
SetPatch. Every boot also checks Workbench startup, CPU identity, MMU
translation and the resident support libraries. The existing `tools`
case checks MuScan and FPU. The WP33 package cases cover software
exception handlers.

All six programs passed on the Mac in both single-step and linked
verification modes. Kublai checks three snapshots from separate boots.
They do not establish completion, audio sync or agreement with silicon.
The audio conversion checks file contents only.

## WP37 — Store dispatch on Apple silicon

Build the host as above, then run `"$hostdir/host" blocks` for correctness
and `"$hostdir/host" stores` for timing. The latter runs one generated
instruction per dispatch with 4 KiB MMU mappings, a hot code slot and
unrelated Chip RAM data. It reports seven CPU-time samples per opcode,
each covering 500,000 dispatches, and checks the PC and stored value.
Scheduling is held at the same phase for every iteration. These timings
include the host harness and do not predict a CM5 application speedup.

The [dispatch tests](../scripts/m68060/dispatch-tests.h) count fetches,
decoder calls and publications. They change a full indexed extension
into a brief one and back, block access to the next page, and patch the
displacement and opcode. A cache hit must still fault on a denied word.
A shortened instruction must never read the old trailing word.

## WP38 — Extended Workbench stress

Use a new folder for each run. The stock WP25 probe remains available
without `--stress`.

```sh
M68060_BLOCKS=verify python3 -B benchmarks/workloads060.py \
    "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" work/stress060 soak --stress --boots 64
M68060_BLOCKS=verify python3 -B benchmarks/workloads060.py \
    "$hostdir/host" "$ROM" "$WORKBENCH" "$LIBS" work/long060 soak --stress --frames 10000
```

Each boot now allocates and frees eight blocks in succession. The probe
tests 64 KiB starting at offsets 0 through 3 in both Fast and Chip RAM.
It writes and verifies four address-dependent patterns per alignment,
yielding to the scheduler before each comparison. That covers 2 MiB
written and 2 MiB checked per boot, including unaligned longwords.
The vector, trap, concurrent FP and desktop checks still run each time.
The longer single boot spends the remaining frames on the idle desktop.

`progress.json` records one row per boot with cycles, interrupts, STOP
wakes, JIT publications and final PC. The runner requires the requested
frame count, consistent cycle totals, at least one publication and at
least one wake, with wakes bounded by accepted interrupts. Counts can
vary between resets because both RAM banks survive. Inspect `host.log`
and `reports` if the runner exits before writing the summary.

The Mac verification run completed 64 boots (one cold and 63 warm),
76,800 frames and 158,145 STOP wakes. All 64 desktops matched. The
probe wrote and verified 128 MiB in total. The separate 10,000-frame
boot passed with 13,157 wakes. These runs exercise the emulated machine
and leave CM5 thermal and physical memory stability for hardware testing.

## WP41 – repeated launches in a single Workbench session

Use the unmodified ROM, Workbench tree, MMULib Libs directory and
extracted Bench tree from the application tests above. Each output
directory must be new. The commands use the Apple silicon host binary.

```sh
export M68060_BLOCKS=verify M68060_LINK=chain
python3 -B benchmarks/pressure060.py "$HOST" "$ROM" "$SYSTEM" "$LIBS" "$BENCH" work/control --control
python3 -B benchmarks/pressure060.py "$HOST" "$ROM" "$SYSTEM" "$LIBS" "$BENCH" work/repeat
unset M68060_BLOCKS M68060_LINK
```

The default runs seven launches without reboot. The control substitutes
Workbench CPU and checks its return code. Both runs stage the same WAD.
Only a temporary copy of DEMO3 gets an earlier end marker (eight tics).
Use --rounds 1 --tics 2134 for the original length. Keep the combined
run within the 59,000-frame limit. Short runs exercise screen allocation
and teardown and cannot be used for FPS comparisons.

Each round requires a fresh timedemo result and complete snapshots.
pressure.json records pre-launch, post-return and post-FLUSH (clean)
values. It shows each library open-count change and drift relative to
the first clean sample. The meter samples Exec lists under Forbid.
Signals describe the measuring task. Bytes outside the largest free
block can span separate memory areas. They are an indicator of allocation
pressure, not a count of lost bytes. The final board_meter record tests
the CM5 DOS output variant in the same guest.

Before WP45, all seven launches finished on the Mac. Clean free Chip and Fast
memory held at 2,015,712 and 11,547,424 bytes. The largest Chip block
grew by 16 bytes on round two and then stayed at 1,819,952. The largest
Fast block held at 7,341,024. The asl.library count progressed from one
to seven. The CPU control stayed flat with no ASL entry. In the pinned
ADoom 1.4.1 executable the call at file offset 0x26d0 opens ASL before
the screen-mode option check. Cleanup at 0x4a9a frees the requester.
No matching close through that base was evident. Never close another
task's library reference in the emulator.

WP41 used 2 MiB Chip, 16 MiB Fast and an 8 MiB payload limit.
The expanded configuration for Rift is described under WP43 below. See CM5.md for the board
procedure.

## WP42 – measured exits on Apple silicon

```sh
python3 -B benchmarks/jit060.py "$HOST" "$ROM" "$SYSTEM" "$LIBS" "$BENCH" work/exits
```

For SysInfo and AIBB startup and one short ADoom run, check the chain
against single stepping first, then rotate three timed modes three times
per application. Each timed run includes boot and final frame output.
The runner requires identical reports, final pixels, cycles, frames and
eligible exit counts across timed runs. Verification has separate counters
because it replays instructions. See summary.json for medians and samples.

With M68060_BLOCKS=1 or verify, select M68060_LINK=direct (default static
branch), dispatch (return through C), or chain (production emit_chain
with a Darwin PC adapter). Only pairs inside one validated register-only
region qualify. The host checks the exact second fragment, resets the
table each frame and retains the page, fault and timer boundaries.
The host lookup check costs time. This measures a limited subset of
guest exits and cannot predict full CM5 kernel performance.

M68060_PROFILE writes a new JSON file. dispatch minus publish counts
single-step cache hits. displaced counts replacements of occupied slots
by different PCs. code_bytes counts emitted bytes including recompilation.
The chain categories primary, secondary, overflow, misses and blocked
partition attempts. conflicts counts rejected stale adapters. Set
M68060_EDGES to a new CSV path for the first 65,536 eligible exits.
The automated runner enables tracing only during verification.

Apple silicon sample with three timed runs per mode and one shared
boot image per workload. Times are median elapsed milliseconds.

| Workload | Dispatch | Chain | Direct | Eligible exits | Chain hits | Secondary | Overflow |
|---|---:|---:|---:|---:|---:|---:|---:|
| SysInfo | 3067.2 | 3083.4 | 3075.1 | 64,767 | 99.39% | 0 | 0 |
| AIBB | 3176.0 | 3198.1 | 3196.6 | 78,575 | 99.42% | 706 | 0 |
| ADoom (8 tics) | 8021.9 | 8113.4 | 8106.7 | 150,627 | 99.24% | 0 | 0 |

All 27 timed runs matched within each workload. The high hit rate
did not yield a consistent speedup here. Keep the static branch as
the default and use the synthetic collision suite for overflow coverage.

## WP43 – expanded memory and file transfer

Set M68060_FAST_MB to 16 (default), 32, 64 or 128. The guest still has
2 MiB Chip. Kickstart probes beyond the bank, including at 0x10000004
in the largest configuration. The host supplies open-bus reads there.
The MMU descriptor and checked block paths use the same bank limit.

In suite mode, M68060_PAYLOAD accepts a read-only file up to 128 MiB.
The original boot aperture remains available. Once MMULib is active the
guest loader uses a tagged longword write to the host-only test port
at 0xdff1fc. The value is the address of an identity-mapped Fast RAM
buffer from Exec. Its big-endian header is PBF1, byte offset and count.
The host validates both ranges and returns at most 64 KiB at offset 12,
clearing the tag on success. The guest uses AmigaDOS Write to create
ordinary files on RAM:. Only offsets and lengths cross the port.
The loader never requests Mac paths. Use trusted inputs as for the
other native JIT tests.

## WP44 – continuous application soak

Use the extracted Bench directory, including executable and data files
for all five jobs. See benchmarks/README.md for the corpus and ADoom
port. Run from the repository root with the stock ROM and MMULib setup
used for the application tests. Allow several hours on Apple silicon.

```sh
bash scripts/m68060/build-host.sh work/mac-host
python3 -B benchmarks/soak060.py work/mac-host/host "$ROM" "$SYSTEM" "$LIBS" "$BENCH" work/mac-soak
```

The runner selects 128 MiB Fast and checked blocks. It launches the full
2,134-tic ADoom DEMO3, Silkcut, Ocean Machine, Starstruck and Rift in
order seven times in one Workbench boot. It stages one executable and
its data at a time, deletes the pair after return and flushes unused
libraries. Each launch records Exec resources before staging, before
and after execution and after cleanup. The final clean sample for each
job is compared with the first clean sample for that same job. Inspect
library counts separately from memory and largest free blocks.

For a shorter diagnostic append e.g. `--rounds 1 --jobs star rift`.
Use a new output directory per run. The original files are only read.
The temporary ADF and packed payload are discarded on normal exit.
Outputs include manifest.json (sizes and SHA-256), reports (raw framed
guest output), host.log (frame and 64-bit cycle counts), frame.ppm
(final framebuffer) and summary.json (verified job timeline). Append
`--analyze` with the same arguments to recheck an existing run.
The host cycle and CIA scheduling clocks now run beyond 2^32 ticks.
A frame cap and wall-time timeout guard against indefinite hangs.

The checker requires stock startup and CPU identity, ordered telemetry,
a complete positive timedemo result, successful demo return codes,
at least 3,000 frames per job and a final completion record. These tests
cover guest execution and allocation. They do not establish audiovisual
accuracy, physical timing, eMMC integrity or thermal stability.

### WP44 – reproducing signal exhaustion

The original CLI had 16 free signal bits. Each of Silkcut, Ocean
Machine and Rift left one allocated in the calling task. With a shared
shell, the mask before Rift in cycle five was 0xfffcffff (two free).
Rift returned zero after only 106 frames. A single bit remained and
ADoom reported a display-buffer allocation failure in cycles six and
seven. The largest free Fast block was still over 114 MiB.

The default launcher runs each program synchronously using SystemTagList
in a new AmigaDOS shell with a 100,000-byte stack. The same Workbench
session, RAM disk, global libraries and memory pools persist. The parent
checks its signal mask after every cleanup. A child exit cannot release
all system-wide resources such as an unclosed library reference.

Append these options to the command above with separate output directories.

* `--signal-probe` runs 19 short guest commands that each claim one
  signal and deliberately retain it. The parent must keep its initial
  mask and receive WARN for every successful claim.
* `--signal-probe --shared-cli` checks the opposite prediction. Claim
  17 fails on this Workbench and so do 18 and 19. The harness checks
  both status codes and the number of allocated bits.
* `--signal-pressure` reserves 14 parent signals on a fresh boot, then
  runs Rift and ADoom. Adding `--shared-cli` reproduces the failure in
  seconds. This negative control is expected to exit nonzero. The raw
  reports retain both results even when validation rejects the first.
* `--shared-cli` alone reproduces the original full shared-shell soak.
  Use it for diagnosis only.

The isolated control and normal soak do not alter global Exec state to
free another program's resources. Use the paired reports to distinguish
signal pressure from free bytes, largest allocation and library counts.

### Seven-cycle result on Apple silicon before WP45

The isolated-shell run took about 95 minutes of wall time. All 35 jobs
returned in one boot with the unmodified Kickstart and MMULib. The last
meter sample was at frame 910,477. The host exited at frame 910,478
after 64,690,406,532 synthetic cycles. The following are elapsed guest
frames between start and end markers, excluding file staging and cleanup.

| Cycle | ADoom | Silkcut | Ocean Machine | Starstruck | Rift | ADoom realtics |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 28882 | 21806 | 22463 | 37377 | 18503 | 19644 |
| 2 | 28863 | 21818 | 22449 | 37366 | 18488 | 19644 |
| 3 | 28852 | 21801 | 22434 | 37360 | 18489 | 19648 |
| 4 | 28875 | 21802 | 22434 | 37360 | 18505 | 19653 |
| 5 | 28870 | 21801 | 22465 | 37376 | 18504 | 19649 |
| 6 | 28880 | 21818 | 22451 | 37362 | 18489 | 19656 |
| 7 | 28867 | 21818 | 22434 | 37361 | 18488 | 19658 |

All ADoom runs completed 2,134 gametics. The median was 19,649 realtics
(about 3.8 fps under synthetic scheduling). The parent mask was 0x0000ffff
after all 35 cleanups. Free Chip memory stayed at 2,015,712 bytes. The
largest Fast block stayed at 120,158,736 bytes. Total free Fast memory
after Rift fell from 132,331,608 in cycle one to 132,330,888 in cycle
seven. Each round still consumed 120 bytes and added an ASL reference.
These global effects remain visible even with separate task lifetimes.
The test does not attempt to free resources owned by third-party guests.

With the two-bit pressure probe on a fresh boot, the shared CLI returned
from Rift after 91 frames and ADoom failed to allocate dbuffer information.
The isolated launcher completed Rift in 18,488 frames and ADoom in 19,644
realtics with both parent signals still free. This reproduces the symptoms
independently of cumulative memory loss on the Mac. Repeat on CM5 to
confirm the cause on hardware.

## WP45 – benchmark resource cleanup

Tracing Exec in the Mac guest showed two separate problems.

* Silkcut, Ocean Machine and Rift each created two message ports and
  deleted one. They closed input.device and deleted the I/O request
  without deleting its reply port. A 34-byte MsgPort occupies 40 bytes
  after rounding. The three ports explain the 120 bytes lost per loop.
* ADoom 1.4.1 freed its ASL requester while leaving asl.library open.
  Each launch retained one more reference, even with a fixed screen mode.

The benchmark command Guard loads a private segment list, checks hunk
sizes and instruction signatures, then installs cleanup at the matching
shutdown site. For Silkcut and Ocean Machine it waits for the depacker
to relocate the program. It clears the instruction cache after changes.
Unknown code at a checked site fails the launch. The executable files,
ROM, system libraries and emulator remain unchanged.

The input cleanup saves the reply port before deleting the request.
It deletes only an empty signal port owned by the current task.
ADoom frees its requester if present and closes its own library base
once. Starstruck needs no intervention. Child still isolates the CLI.
Use the pinned builds. These offsets are specific to this corpus.

Run the WP41 and WP44 commands above for the corrected behaviour.
Append `--original` to either runner to reproduce the old shutdown
paths with the same launcher and retain the measurements. Use that
flag also when analysing a pre-WP45 soak. The shared CLI diagnostic
always uses the original programs. Normal runs reject an increase in
ASL opens or a loss of free Fast RAM relative to the first cleanup
of the same job. The soak also checks each demo against its own
pre-launch memory, even for one round.

In a three-launch ADoom control, the clean ASL count rose from one
to three. Two seven-launch runs with cleanup, including checked JIT
chaining, returned to zero every time. Free Fast RAM stayed at
11,603,720 bytes after each launch in the 16 MiB configuration.

### Seven-cycle Mac verification

With the same corpus hashes as WP44, one 128 MiB Fast boot completed
all 35 jobs in 909,833 measured frames. The seven full 2,134-tic ADoom
runs took 19,639 to 19,642 realtics, with a median of 19,640.

| After cleanup | WP44 | WP45 |
|---|---:|---:|
| Free Fast bytes after first Rift | 132,331,608 | 132,388,024 |
| Free Fast bytes after seventh Rift | 132,330,888 | 132,388,024 |
| Fast bytes lost per subsequent loop | 120 | 0 |
| ASL opens after seventh Rift | 7 | 0 |

The initial 132,389,232 free Fast bytes fell by 1,208 on the first
ADoom launch. This one-time difference persisted. All 35 clean samples
then agreed on free Fast bytes, largest Fast block (132,225,504), free
Chip bytes (2,015,712), parent signal mask (0x0000ffff) and ASL opens
(zero). Rechecking the WP44 raw reports with the new checks detected
both leaks. A scratch ADoom copy with one changed cleanup instruction
returned status 20 before starting the timedemo.

## WP47 – guest application compatibility

The WP36 command also accepts these cases with the same private
Workbench, MMULib and ROM. Use a new output directory for every case.
The archives are pinned by SHA-256 in benchmarks/apps060.py. Store the
original releases locally. Only the named members enter a scratch ADF.

| Case | Release | Pass condition |
|---|---|---|
| dopus | [Directory Opus 4.16](https://aminet.net/package/util/dopus/DOpus416JRbin) | ARexx scans SYS:, copies 736 bytes into RAM: and requests quit. Check script status and every copied byte. |
| phxass | [PhxAss](https://aminet.net/package/dev/asm/PhxAss) | Assemble two 1,024-addition programs inside AmigaDOS and run them. The positive and negative controls return 0 and 5. |
| amigae | [Amiga E 3.3a](https://aminet.net/package/dev/e/amigae33a) | Compile and execute a sum from 1 through 4,096. Require exactly sum=8390656. |
| whdload | [WHDLoad](https://www.whdload.de/) | Run the repository's small slave with PRELOAD and save the computed big-endian value 007ff800 via the resident loader before returning to DOS. |
| bluecode | [Blue Code](https://aminet.net/package/demo/aga/BlueCode) | Compare full framebuffers at 1,200 and 2,200 frames. |
| proton | [Proton](https://aminet.net/package/demo/aga/RSN-Proton) | Compare full framebuffers at 1,200 and 2,200 frames. |

DOpus needs System/RexxMast and Rexxc/RX and WaitForPort in the source
system. Start the server before measuring. The bundled dopus.library
22.18 opens six libraries during initialisation and originally closed
four on expunge. Three repeated runs retained one utility.library and
one mathieeesingbas.library reference each. The launcher extends the
code hunk of that exact library in the disposable ADF to close its own
two bases. It refuses a different binary. The original archive remains
unchanged. Three repeat runs then had no open-count drift.

Use Join to stage the Amiga E source and WHDLoad inputs. On the test
system each Copy invocation retained 65,544 Fast bytes. Disable the
compiler's persistent module cache. Keep WHDLoad's preload directory
separate from its open output stream. For all four returning cases the
runner checks the startup identity, guest outputs, before/after Exec
signal mask and library counts, and rejects Fast RAM losses of 64 KiB
or more. Small changes can include RAM disk results. Each application
gets a fresh boot. The WP45 one-boot test retains its stricter checks.

The WHDLoad case covers a purpose-built slave and the save/exit path.
The two intro frame references are Mac regression baselines. Physical
display fidelity, audio timing and game compatibility need separate tests.

## WP48 – regression runner

Run from the repository root on Apple silicon. Use the build environment
above with Clang, VASM, Python with Capstone and amitools, and lha.
The native script uses MPFR and GMP when installed. The optional
`--musashi` flag requires the patched machine68k reference described
in 68060.md. Use a new output directory per run.

```sh
python3 -B benchmarks/regress060.py quick work/regress-quick --seed 68060
python3 -B benchmarks/regress060.py standard work/regress-standard \
  --rom "$ROM" --system "$WORKBENCH" --libs "$LIBS" --archive "$MMULIB_LHA" \
  --bench "$BENCH" --corpus work/aminet --fetch
python3 -B benchmarks/regress060.py extended work/regress-extended \
  --rom "$ROM" --system "$WORKBENCH" --libs "$LIBS" --archive "$MMULIB_LHA" \
  --bench "$BENCH" --corpus work/aminet --baseline work/regress-standard/report.json
```

* Quick runs offline tests, native CPU regressions and host checks
  including the MMU, JIT, DMA, FP and Reference060. No ROM is required.
* Standard adds a fresh host build, four stress boots, MMULib tools,
  the application suite, seven intro checkpoints, one full ADoom
  timedemo and seven short launches with checked exit chaining.
* Extended adds all 35 continuous jobs in one boot. Allow several hours.

Use the extracted Bench directory, the stock Workbench tree, the MMULib
archive and its extracted Libs directory. The optional fetch flag only
downloads missing pinned application archives. If a published file
changes, preserve the pinned build for comparison. Keep all private
inputs and report directories out of Git.

Both reports are updated after each stage. Inspect report.md for
failures and measured changes and report.json for commands, settings,
hashes, resource counters and timings. Rerun commands in the same shell
environment with new output paths. Nonzero subprocess status or invalid
required telemetry fails the runner. A failed host build stops dependent
tests. Optional baseline comparisons require a passing report and a
matching ROM when both reports supply one. Changes are percentages
relative to the baseline. Timing changes and final framebuffer differences
are informational because host load and live clocks can vary. Dedicated
frame checkpoints still require an exact match.

When a separate seven-cycle soak has already finished, add
`--soak-from /path/to/soak` to extended. This checks corpus hashes,
copies the raw telemetry and runs the full verifier on the copy.
The report marks this stage as rechecked. Its duration is analysis time.
Use the same host and ROM for the original run. A recording by itself
cannot attest to the binary or ROM that produced it.

## WP49 – operating system compatibility

Use the Apple silicon host and tools above. Supply your own decrypted
ROMs and matching system files. Keep the configuration and outputs
private. The runner writes logs, guest reports, PPMs and results.json
in a new directory. It builds temporary floppies and leaves the sources
unchanged. Example local configuration with absolute paths

```json
{
  "roms": {
    "13": "/media/34.5.rom", "204": "/media/37.175.rom",
    "30": "/media/39.106.rom", "31": "/media/40.68.rom",
    "314": "/media/46.143.rom", "32": "/media/47.96.rom"
  },
  "systems": {
    "31": "/media/WB31", "39": "/media/WB39",
    "314": "/media/WB314", "32": "/media/WB32"
  },
  "libs": "/media/MMULib/Libs"
}
```

```sh
bash scripts/m68060/build-host.sh work/os-build
python3 -B benchmarks/os060.py work/os-build/host local.json work/os
python3 -B benchmarks/os060.py work/os-build/host local.json work/os-adapt --adapt-204
```

Standard and extended regressions accept `--os-config local.json` to
include the stock matrix. The separate adaptation is opt-in. These are
specific pixel and guest-state regressions. A passing run means the
results match the table, including the one known reset.

| ROM | Empty DF0 at frame 620 | Bootable FFS floppy, cold and warm at frame 1200 |
|---|---|---|
| A500 1.3 (34.5) | Hand and disk, DFP | Unchecked |
| A500+ 2.04 (37.175) | Stock resets at $F80CD8 even with DFP | Unchecked |
| A1200 3.0 (39.106) | Disk prompt, DFP | Unchecked |
| A1200 3.1 (40.68) | Disk prompt, DFP | WB 3.1 and OS 3.9 with ROM Update, DFP |
| A1200 3.1.4 (46.143) | Disk prompt | WB 3.1.4, bare and stock MMULib |
| A1200 3.2 (47.96) | Disk prompt | WB 3.2, bare and stock MMULib |
| Bundled AROS extension and main ROM | AROS logo | Unchecked |

The host mirrors 256 KiB ROMs, maps a single 512 KiB image at $F80000
and accepts a 1 MiB extension-first pair with the first bank at $E00000.
AROS probes unpopulated RAM and Zorro III configuration space. Those
reads return open bus. The AROS logo check does not exercise its desktop.

Older Exec task switchers can fail on 68060 FPU frames. With the normal
FPU enabled, the 1.3, 3.0 and 3.1 probes all reset. `M68060_DFP=1`
starts the guest with PCR.DFP set on each reset and retains 68060 frame
semantics. The stock 2.04 case is narrowly identified by ROM digest,
exit status and reset address. A separate experiment on a temporary
copy of 37.175 changes the task-switch mask at offset $5ED from $18
to $10 and updates the checksum. This prevents selecting FPU switching
on the 040 CPU flag alone. The adapted copy reaches the disk prompt
with DFP. It is never used as the stock result.

Each system tree supplies C/LoadWB, MakeDir, Assign and SetPatch under
C. The SetPatch versions in order of WB 3.1, OS 3.9, WB 3.1.4 and WB 3.2
are 40.16, 44.13, 45.15 and 47.4. Except on WB 3.1, also supply
Libs/{workbench,icon,diskfont,asl}.library. For 3.2 include the A1200
Modules disk libraries. For 3.9 use the Emergency-Boot commands with
the OS-Version3.9/Workbench3.9 SetPatch, libraries and Devs/AmigaOS ROM
Update. Only that test enables `M68060_ROMUPDATE=1`. The host permits
one supervisor RESET/JMP (A0) at $F80DC8 on 40.68, retaining RAM.
The runner requires a pre-update CPU report and ROMUpdate 44.26 on
both subsequent boots. Other guest RESETs remain fatal.

These minimal boot disks exercise SetPatch, CPU detection and LoadWB.
The MMULib cases require AttnFlags $80FF, 68060.library 47.2 and
mmu.library 47.12 after SetPatch. The host compares cold and warm
framebuffers byte for byte and the runner checks the final PPM against
the visually inspected hashes in benchmarks/os060-frames.json. The
tests cover desktop startup only, with no installer or interactive use.

### Independent hardfile and directory checks

```sh
python3 -B benchmarks/os060_storage.py /Applications/FS-UAE.app/Contents/MacOS/fs-uae \
  /media/40.68.rom /media/WB31 work/storage
```

This opens three temporary FS-UAE A1200 sessions. Also provide C/Type.
After SetPatch and LoadWB, a guest command copies a fresh challenge to
SYS:Proof. The Mac verifies the result after each session closes.
All three configurations passed on the Mac, including a directory
boot, an 8 MiB FFS hardfile boot and a directory boot reading a second
FFS hardfile. These checks use FS-UAE's own CPU and storage drivers.
Pi4000 board-side folder and hardfile I/O still require hardware testing.
