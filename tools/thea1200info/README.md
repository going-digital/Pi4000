# TheA1200Info

Run `TheA1200Info` from an AmigaDOS shell on Pi4000. To save the report,
run `TheA1200Info >RAM:info.txt`. Return code 0 indicates successful output.
A DOS open or write failure returns 20. The command has no options.

Build from the repository root with Python 3 and vasmm68k_mot. Choose a
new output filename and transfer the Amiga executable in binary mode.

```sh
python3 -B benchmarks/thea_info.py TheA1200Info
```

The [paired image builder](../../docs/68060.md#paired-private-test-boots)
installs the command in C on both test images. It copies the original
Workbench CPU command unchanged. The 060 profile uses the original MMULib
files with a private Exec task-switch ROM and deferred FPU detection.

## Reading the report

* CPU and FPU identify the emulated processor and configured integrated
  FPU. Rev is the emulated PCR revision. PCR.DFP indicates temporary
  disablement. The command executes no floating-point instructions.
* Exec support shows what software sees in AFF_68881 and AFF_68882.
  With stock 060 support the original CPU 45.10 may print 68882 while
  TheA1200Info reports Integrated 68060. The command leaves both flags
  alone. It looks up libraries already resident in Exec without loading them.
* TC and CACR are the guest control registers. Their enable bits describe
  guest configuration. Host JIT translations count translation events
  since host start modulo 2^32. The Mac emits single instructions and
  the kernel also emits blocks, so counts are specific to each host.
* The Pi host requests board revision, measured ARM clock and SoC
  temperature from firmware. Model names use the
  [Raspberry Pi revision codes](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#new-style-revision-codes).
  A busy or unavailable mailbox yields a generic Pi label and unavailable
  measurements. The Mac reports Apple silicon and omits Pi sensors.
* AGA+ and 68060+ are reserved feature flags. Neither is implemented.
  On older Pi4000 hosts without a valid signature only the Exec and
  library section is available. This is a Pi4000-specific tool, intended
  for its virtual I/O map.

## Read-only interface

The guest reads 16 aligned big-endian longwords from $DE7F00 under
Exec Forbid. Word 0 starts a snapshot. Reading word 5 on Pi requests
a single set of measurements. Reads beyond the block use the ordinary
bus handler. The guest checks the signature before reading controls.

| Long index | Meaning |
| --- | --- |
| 0 | $41313201, A12 protocol 1 |
| 1–3 | CPU number, integrated FPU configured, JIT translations |
| 4–5 | Host (1 Mac, 2 Pi), firmware board revision or zero |
| 6–7 | Measured MHz (zero unavailable), degrees Celsius ($FFFFFFFF unavailable) |
| 8 | AGA+ bit 0, 68060+ bit 1 |
| 9–15 | NUL-terminated Emu68 build version |

See [Mac regression instructions](../../docs/Host060.md). Sensor parsing
is tested with simulated firmware responses. Physical board readings
still require validation.
