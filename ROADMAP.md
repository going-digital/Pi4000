# Planned

What is still to come, roughly by importance. Finished items move to the
release notes and disappear from here.

## Next

- **Choosing the access point in the WLAN menu** – when several devices send
  the same network name (router and repeater), Pi4000 takes the strongest; a
  choice in the menu would let you pick a specific one.
- **USB gamepads and USB sticks on the Raspberry Pi 4 / 400** – keyboard and
  mouse work through Pi4000's own xHCI driver for the VL805; other device
  classes are not tested there yet.

## CM5 follow-up

- Bring up onboard Wi-Fi and SMB file transfers between the Mac and Pi4000.
  Add a SANA-II Ethernet interface for AmigaOS network tools and test it
  alongside SMB, including reconnects and transfers during emulation.
- Implement temperature-controlled fan speed on the official CM5 IO Board.
  Verify startup, speed feedback and fallback behaviour under sustained load.
  Add an optional compatible fan connector and control circuit to TheA1200plus.
  Check its pinout, power budget and GPIO assignments before PCB layout.

## TheA1200plus enhanced Amiga research

- Explore an optional enhanced Amiga profile in the spirit of the ZX Spectrum
  Next. Inventory CD32 peripherals and identify software that could use them.
  Compare Akiko-compatible chunky-to-planar conversion with optimized 68k
  routines under Emu68 on CM4 and CM5. Measure full frame time, including
  register accesses and memory copies, and verify identical bitplane output.
  Assess compatibility with existing CD32 software separately from the
  benefit to new applications. Keep the standard Amiga profile unchanged.

## Later

- **USB storage (SSD, stick) as a drive for the Amiga** – first as an extra
  drive next to the SD card, booting from USB after that. On the Pi 3 it brings
  robustness rather than speed (USB 2.0).
- **RTG:** a blitter for the uaegfx card.
