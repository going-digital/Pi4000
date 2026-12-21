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
"$out/host" rom "$ROM" "$out/kick.ppm" 280
"$out/host" rom "$ROM" "$out/desktop.ppm" 1100 "$ADF"
```

| Capture | PAL frame | Interrupts | STOP wakes | Observed |
| --- | ---: | ---: | ---: | --- |
| Kickstart | 280 | 658 | 568 | Boing ball and floppy prompt |
| Workbench | 1100 | 1776 | 1712 | Desktop with Ram Disk and MacTest |

The CLI accepts 1 to 10000 frames. A successful ROM run requires a wake
from STOP and reaching the target frame. Only the regression script checks
the image. TRACE=1 prints guest instructions and can generate large logs.

## Scope

The host links Emu68's AArch64 instruction emitters, strict FP, MMU and
exception runtime with Pi4000's AGA core. It revalidates instruction bytes
on dispatch, publishes one instruction per translation using MAP_JIT and
routes memory operations through the MMU gateway. The host handles Bcc,
BSR, DBcc and STOP scheduling. The memory map includes 2 MiB chip RAM and
16 MiB at 0x08000000. The output doubles each scanline for display.

CIA timing is approximate, blits complete immediately and a scheduler tick
is independent of actual instruction cost. There is no interactive input,
audio output, persistent storage, warm reset or CM5 peripheral model.
Unsupported helpers may terminate the process. The separate AmigaDOS matrix below exercises MMULib startup. These results establish a boot path and repeatable
regression targets. CM5 timing, multi-instruction translation and physical
68060 behaviour still require separate validation.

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

| Cases | Boots | Purpose |
| --- | ---: | --- |
| baseline, traps, bare-switch, bare-pair | 4 | No CPU libraries, private vectors and scheduler |
| mmu | 1 | Open mmu.library independently |
| cpu, setpatch, loader | 3 | Original direct open, SetPatch and 680x0.library |
| fixed, fixed-loader, fixed-switch, fixed-pair | 4 | Original CPU library with deferred FPU detection and repeated handler tests |
| pkg-* | 8 | CAS2, CHK2, transcendental functions, packed decimal, tiny values, range, underflow and nested DFP retry |
| early-fixed* and early-pkg-* | 12 | Repeat the last two groups using the earlier paired adaptations |

The case names follow the Copperline runner. The result flags specify
which adaptations actually ran. Both profiles use the local 060 Exec
task-switch changes. The deferred profile preserves the ROM's original
FPU probe. This avoids Exec issuing FSAVE while the stock CPU library
has PCR.DFP set during initialisation. To make the private test ROM
separately, pass --defer-fpu to benchmarks/exec060.py. The original
ROM and library files remain unchanged. Do not distribute staged copies.

On the test Mac all 32 boots passed twice. CheckCore, Check060, CheckDFP,
CheckRound and CheckVectors returned zero in baseline and both fixed
profiles. CheckID returns 21 before CPU support on bare boots. With
support loaded, both profiles reported 68060.library 47.2, mmu.library
47.12, PCR $04300001 and TC $8000 in the full reference run. All 17
functional fields matched the Copperline fixture. This suite does not
validate an unmodified Kickstart or replace physical CPU and CM5 tests.

### Integrated FPU identification

Workbench 3.1.4 CPU 45.10 selects the first matching flag in the order
68882, 68881, FPU40. The stock library sets all three with deferred FPU
detection. The command consequently prints 68882 even though the CPU has
an integrated FPU. Changing Exec flags would change capability checks too.

The [local builder](../benchmarks/cpu060.py) verifies the source and
output hashes. It replaces only the 46-byte label selector at file offset
$F5E. The new selector prefers the existing 68040/060-FPU label when both
AFF_68060 and AFF_FPU40 are set. All other cases keep the original priority.
To build a separate command for private use, choose a new output filename.

```sh
python3 -B benchmarks/cpu060.py "$WORKBENCH/C/CPU" /path/private/CPU060
```

Copy the file in binary mode to the test Amiga. Run `CPU060` and
`CPU060 FPUTYPE` alongside the original. The original command and other
utilities retain their own display logic. Keep the generated file private.

The Mac runner stages the original as CPUStock and the corrected copy as
CPU. It compares both summaries, FPUTYPE responses, 68881 and 68882 CHECK
return codes and the CPU snapshot before and after. The baseline also
executes the assembled selector on all 256 possible flag bytes using a
mock ExecBase.

| Boot profile | Count | AttnFlags | Original FPUTYPE | Corrected FPUTYPE |
| --- | ---: | --- | --- | --- |
| Stock CPU library, deferred | 15 | $80FF | 68882 | 68040/060-FPU |
| Adapted CPU library, early | 12 | $80CF | 68040/060-FPU | 68040/060-FPU |
| No CPU library | 5 | $804F | 68040/060-FPU | 68040/060-FPU |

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
