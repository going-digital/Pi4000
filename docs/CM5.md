# Pi4000 on the Raspberry Pi Compute Module 5 (first pass)

This branch adds an experimental BCM2712 kernel, `kernel-pi5.img`, built with
`PI=5 scripts/build-kernel.sh`. config.txt loads it from a `[pi5]` section, so
the same card works on a CM5, a Pi 5 or a Pi 500.

Status: **build-verified only, never run on hardware.** It is a first pass
aimed at boot, picture, keyboard and SD. It has no sound, Wi-Fi, Bluetooth,
Ethernet or RTG yet.

## What it is made of

| Part | Source | Notes |
|---|---|---|
| BCM2712 boot: 40-bit PA MMU, early maps of SoC/RP1/uncached window, Aff1 core numbers, EL1 secondary entry, GIC-400 routing, `/memory` carve below 2 GB | upstream Emu68 BCM2712 port (michalsc/Emu68 PR 359, captain-amygdala) | Taken as is, except: PiStorm/Efinix parts left out; the Pi 5 board's RP1 Ethernet-PHY reset and Wi-Fi power-up are compiled out (`PI4000_BCM2712_RP1`, `PI4000_BCM2712_WIFI`). TCR and the secondary entry change only under `BCM2712`, so Pi 3/4 kernels keep their own. |
| Secondary cores | Pi4000 | All three are woken by PSCI `CPU_ON` (upstream woke only CPU 2): core 0 JIT, core 1 USB, core 2 I/O, core 3 AGA chipset, as on the Pi 4. |
| Console | Pi4000 | BCM2712 debug UART (uart10), not the PiStorm bit-banged GPIO serial. |
| Mailbox | Pi4000 | Same locked property path; request page in the uncached window at PA 0x3E01F000 (low memory holds the trusted firmware), VPU address via the 0xC0000000 alias. |
| Picture | Pi4000 `aga_hvs.c` | `hvs_gen 0`: a firmware framebuffer (at most 1280 x 720, 32 bit, the firmware scales it to the HDMI mode). Each frame is copied in, nearest neighbour, using the existing crop and fit settings. The BCM2712 HVS (VideoCore VII) is not driven yet; every Pi 4 HVS/PixelValve access lands in a RAM shadow block. No OSD plane (F11 menu may not show) and no RTG hand-over. |
| Keyboard / mouse | Pi4000 TinyUSB + DWC2 (the Pi 3 stack) | The CM5's CM4-compatible USB 2 pins (103/105) are wired to the BCM2712's DWC2 controller, PA 0x10_0048_0000, mapped at 0xf2e80000. DMA is identity (`/axi`), below 4 GB. The RP1 xHCIs (CM5 USB 3 pins) are not used. |
| SD / eMMC | Pi4000 `bm_sd_emmc2.h` | The BCM2712 sdio1 is a standard SDHCI too, at 0xf2fff000; the firmware has already set up its pins. |
| Reboot / power off | Pi4000 | BCM2712 PM watchdog at 0xf2100000. |
| Switched off on BCM2712 | Pi4000 | HDMI audio (VC6 MAI), V3D effects, Wi-Fi, Bluetooth, network, the Pi 3 PWM jack. |

## Bring-up checklist

1. Debug UART (115200): `[BOOT] Early BCM2712 ...`, then
   `[BOOT] Waking CPU n via PSCI_CPU_ON` for n = 1, 2, 3 with rc=0.
2. `[BOOT] BCM2712 DWC2 USB mapped`, then `[FRF-NATIVE-USB] firmware power rc=0`
   and TinyUSB device lines once a keyboard is plugged in.
3. `[AGA] HVS: BCM2712 framebuffer WxH at ...` and the Amiga picture on HDMI.
4. SD: Kickstart from `amiga/rom` found, ADFs listed.

## Known risks

- The DWC2's power domain and PHY are assumed to come up from the same
  mailbox call as on the Pi 3; if not, USB stays silent.
- Firmware framebuffer copying runs on the chipset core (about 3.7 MB a frame
  at 1280 x 720). The A76 should manage this, but it hasn't been measured.
- The upstream BCM2712 boot code itself is unmerged and was written for
  PiStorm on a Pi 5.
