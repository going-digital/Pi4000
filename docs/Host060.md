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
Unsupported helpers may terminate the process. The desktop test does not
exercise MMULib startup. These results establish a boot path and repeatable
regression targets. CM5 timing, multi-instruction translation and physical
68060 behaviour still require separate validation.
