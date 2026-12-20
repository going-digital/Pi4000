# Pi4000 on the Raspberry Pi Compute Module 4

This branch adds a Compute Module 4 target to the Pi 4 kernel
(`kernel-pi4.img`), for carrier boards such as TheA1200plus where the CM4's
single PCIe lane goes to an M.2 slot instead of a VL805 USB controller.

Status: **build-verified only, not yet run on hardware.**

See [Measuring Emu68 on CM4](CM4-PERFORMANCE.md) for optional JIT optimisations, Cortex-A72 tuning and profiling.

## What differs from a Pi 4B

| | Pi 4B / Pi 400 | CM4 |
|---|---|---|
| USB host | VIA VL805 behind PCIe | BCM2711 built-in xHCI at bus `0x7e9c0000` (`/scb`) |
| PCIe | brought up by `bm_xhci.c` for the VL805 | **not touched** by the kernel: left to the carrier (M.2 NVMe) |
| config.txt | – | `[cm4]` `otg_mode=1` routes the USB 2 PHY to the xHCI |
| Board type (revision code) | `0x11` / `0x13` | `0x14` |

Everything else (HVS/HDMI video and sound, SD or eMMC on EMMC2, Wi-Fi and
Bluetooth on the CYW43455) is the same SoC block as on a Pi 4B and uses the
existing code unchanged.

## Choosing the USB controller

`bm_xhci.c` reads the board revision through the mailbox. On a CM4 it uses the
built-in xHCI: it powers the USB domain (`SET_POWER_STATE`, device 3), finds
the controller through `/scb`'s ranges and then runs the same xHCI code as for
the VL805, including USB 2 hubs (a keyboard behind a hub such as the FE1.1s
works the same way as on a Pi 4 hub). DMA on `/scb` is identity-mapped, so
the rings and contexts in the existing 2 MB DMA block need no change.

To force either path, add one of these to `cmdline.txt`:

    pi4000.usb=builtin
    pi4000.usb=vl805

## Core layout (fixed)

| Core | Job | Where |
|---|---|---|
| 0 | 68k JIT (Emu68), chip RAM trap path | `M68K_StartEmu`, `aga_glue.c` |
| 1 | USB host: keyboard, mouse, USB audio | `bm_xhci_main` |
| 2 | I/O and presentation: HVS/HDMI, disks, RTC, Wi-Fi, Bluetooth, OSD | `secondary_boot` loop in `start.c` |
| 3 | AGA chipset (AGA-Storm): copper, blitter, Paula, CIAs | `aga_chipset_main` |

## Bring-up checklist

1. Serial log (`enable_uart=1`, GPIO 14/15) should show
   `[XHCI] board revision ..., type 14` and `[XHCI] CM4 USB: built-in xHCI at ...`.
2. `[XHCI] controller: version 110, ... ports` – the controller answered.
3. `[XHCI] hub on slot ...` then `[XHCI] ready: 1 keyboard(s)`.
4. With an NVMe drive fitted, confirm boot is unaffected (the kernel does not
   touch PCIe on a CM4).

## Licence

The combined firmware links AGA-Storm (GPL-2.0-only) with Emu68 (MPL-2.0) and
is distributed under GPL-2.0. `bm_xhci.c` is MIT.

## TheA1200plus rev 0.6 case LEDs

Build the carrier-specific kernel with `THEA1200PLUS_LEDS=ON PI=4 scripts/build-kernel.sh`.
Copy `work/build/Emu68-pi4.img` to the boot partition as `kernel-pi4.img`.
Generic builds leave these pins untouched. Only use the LED build on a carrier
with GPIO23–25 reserved for these outputs. Both JP3 positions use high for on.
Verify the original cable wiring and polarity before connecting J15.

| LED | GPIO | Guest signal |
| --- | --- | --- |
| H.Disk (red) | 23 | bmhd.device block and folder requests, held for 100 ms after completion |
| F. Disk (yellow) | 24 | Any connected virtual floppy motor latched on, including while deselected |
| Power (green) | 25 | CIA-A PA1 (/LED) driven low gives full brightness. High or input gives 25% duty at 250 Hz. |

Power follows the virtual CIA even when audio filtering is disabled. The PWM
uses host time. Its duty cycle is a starting point for the original LED and
software timing may vary under load. Check brightness, flicker and frame
pacing on hardware. The outputs revert to Power only when the chipset parks.

Run `scripts/test-case-leds.sh` for host checks. On hardware, check the boot
log for `TheA1200plus case LEDs: GPIO23-25`, toggle the Amiga filter, spin up
an ADF, then access a mounted hard disk. Check each light and simultaneous
activity.
