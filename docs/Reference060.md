# Reference060

Use a disposable boot with a full 68060, MMU, enabled FPU and configured
CPU support. This AmigaDOS test checks Exec's 060 and FPU flags before
Supervisor entry. It temporarily masks interrupts and replaces VBR with
a private copy for TRAP, MOVEP and FSIN. It restores VBR, DFC and FP
registers before returning. Avoid running it on an LC/EC part, a system
reporting a false CPU identity or while other tasks are writing files.
A CPU or handler defect could require a reset.

Build on the Mac from the repository root with vasm on PATH.

```sh
python3 -B benchmarks/reference060.py build Reference060
```

Copy the executable in binary mode to the Amiga. Redirect the report in
Shell, then copy the text file back before powering off.

```text
Reference060 >RAM:actual.txt
```

RC 20 indicates a failed prerequisite or output failure. RC 0 indicates
capture completed. Record the board, CPU revision, OS and library versions
alongside each report. Use separate filenames for physical and emulated
results. Avoid labelling an emulator capture as hardware.

```sh
python3 -B benchmarks/reference060.py show actual.txt
python3 -B benchmarks/reference060.py compare actual.txt candidate.txt
python3 -B benchmarks/reference060.py copperline "$ROM" "$WORKBENCH" "$LIBS" copper.txt --app "$COPPERLINE"
```

The Copperline command uses the private [WP15 setup](68060.md) in a
temporary disk. Two captures with patched Copperline on Kickstart 46.143
matched byte for byte. No physical reference has been collected yet.

The versioned report contains 20 eight-digit hexadecimal words in the
order printed by show. The comparator lists both values and returns
nonzero for functional differences or malformed reports. PCR, CACR and
TC vary by configuration and are informational unless --strict is set.
PLPAR compares the low 12 address bits of a mapped data address.
It does not alter page tables or test protection. Floating-point fields
include the extended 1/3 result with padding cleared, FPSR, FINT and the
FSAVE header. Each exception records its format/vector word and saved PC
relative to the next instruction, independent of load address.
