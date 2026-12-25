# EmuLab for THEA1200

In the Pandory terminal run `sh /mnt/diag` and select a test. The original
`sh /mnt/emu` still works. Keep network adapters disconnected during testing.
Results go to a fresh Emu68/Results/run.* on the USB stick. Each includes a
hardware inventory with input interfaces, available HID report descriptors,
sound cards, framebuffer details and memory. Wait for the saved message,
exit Pandory and shut down before moving the stick back to the Mac.

## Keyboard

1. Run `sh /mnt/diag keys`. Choose the event number labelled keyboard.
   Use the built-in keyboard alone and leave the mouse still.
2. Press Return to begin at HOME, or enter a label from Emu68/Lab/keys.txt
   to resume. Labels are case sensitive. An extra label such as Fn1 tests
   a single additional key.
3. Press Return to arm each trial. Release Return and wait for the tap prompt.
   Tap the named key once within six seconds. Test modifiers on their own.
   Press Return to save, r to retry or q to discard and finish.
   At the next arm prompt use s to skip absent keys or q to finish.
4. If HOME gives no event, skip it and complete the rest. Try HOME again
   using an event marked home or a consumer control interface. Record any
   system action you see. If HOME closes the app, restart at Help.
   Every confirmed row is synced separately.

keys.csv separates Linux EV_KEY, MSC_SCAN and a possible USB usage page and
usage ID derived from a packed scan. For example 0007:0004 is page 7, usage 4.
A candidate still needs checking against the device descriptor. When available,
the last two fields hold the first and last distinct raw reports of a trial.
Matching uses bus, vendor and product, so disconnect identical peripherals.
A raw-only pair can come from a sibling interface. Empty fields mean unavailable.
No scan or report means we cannot establish a HID usage from evdev alone.
Do not type other text during an armed trial.

## Other tests

- `sh /mnt/diag mouse` measures travel, buttons and wheel for eight seconds.
- `sh /mnt/diag audio` lists PCM nodes. Select the HDMI playback node
  and start at low volume. Confirm left then right. A successful write alone
  cannot confirm the physical output.
- `sh /mnt/diag speed` runs one unpaced boot. Results/speed.* contains
  profile.json and screen.ppm. The measured interval includes capture work.
  This measures boot throughput, not delivered HDMI frames per second.
- `sh /mnt/diag live` selects aspect (4:3), sharp (filtered 4:3), pixel
  (800 by 572 line-doubled raster), integer (largest whole multiple, minimum
  one), or stretch. Crop removes X pixels per side and Y doubled lines per
  top and bottom edge. Offset moves right and down in display pixels.
  Oversize images clip. Blank fields use defaults with input and sound off.
  Exit with HOME on the built-in keyboard or F12 on an external keyboard.
  Ctrl-C is available when the built-in keyboard is not grabbed.

## Build and validation

Use the Linux host from scripts/m68060/build-host.sh with EMU_HOST_TARGET=linux.
Run `bash scripts/pandory/lab-package.sh BUILD NEW_DIRECTORY` with Zig and
SquashFS tools installed. Use test-package.sh with that directory and the
same VM prerequisites as SM11. The package contains no ROMs or disks.
The private Workbench fixture is used only when supplied for the VM.
