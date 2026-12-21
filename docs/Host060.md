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
| Kickstart | 310 | 710 | 678 | Boing ball and floppy prompt |
| Workbench | 1100 | 1782 | 1719 | Desktop with Ram Disk and MacTest |

WP22 uses the kernel's instruction-specific status masks. The old host
cleared X on CLR and MOVEQ, changing execution through subsequent ADDX
instructions. The unchanged Kickstart image hash now matches at frame
310. The Workbench checkpoint and image hash are unchanged.

The CLI accepts 1 to 10000 frames. A successful ROM run requires a wake
from STOP and reaching the target frame. Only the regression script checks
the image. TRACE=1 prints guest instructions and can generate large logs.

## Scope

The host links Emu68's AArch64 instruction emitters, strict FP, MMU and
exception runtime with Pi4000's AGA core. It revalidates instruction bytes
on dispatch, defaults to one instruction per MAP_JIT translation and
routes memory operations through the MMU gateway. The host handles Bcc,
BSR, DBcc and STOP scheduling. The memory map includes 2 MiB chip RAM and
16 MiB at 0x08000000. The output doubles each scanline for display.

CIA timing is approximate, blits complete immediately and a scheduler tick
is independent of actual instruction cost. There is no interactive input,
audio output, persistent storage, warm reset or CM5 peripheral model.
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

The default runs 15 boots using the supplied Kickstart byte for byte and
original MMULib files. Start with a clean Workbench. SetPatch installs CPU
support before Workbench starts. The direct-open case is a separate probe.
Each report records `rom_profile`, `rom_sha256` and `adapted_library`.

| Default cases | Boots | Purpose |
| --- | ---: | --- |
| cpu, setpatch, loader | 3 | Direct open, SetPatch and optional 680x0.library |
| fixed, fixed-loader, fixed-switch, fixed-pair | 4 | Repeated handlers and one- and two-task floating-point checks |
| pkg-* | 8 | CAS2, CHK2, transcendental functions, decimal, tiny values, range, underflow and nested DFP retry |

Append `--regressions` to include all 32 historical controls. Select one
with e.g. `--case adapted-fixed-pair` or `--case early-fixed-pair`.

| Additional cases | Boots | ROM and support |
| --- | ---: | --- |
| adapted-* | 15 | Task-switch changes with the original FPU probe and stock libraries |
| early-fixed* and early-pkg-* | 12 | Early FPU detection, task-switch changes and adapted CPU library |
| baseline, traps, bare-switch, bare-pair, mmu | 5 | Early ROM with no CPU library, including an isolated mmu.library open |

All 47 passed on Apple silicon. In the original ROM fixed case, Exec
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
