THEA1200plus / Emu68 for Pandory1200 v1

Leave network adapters disconnected. On THEA1200 use USB Media Access,
choose Pandory > Start Terminal (Linux), then type

  sh /mnt/emu

Wait for "Emu68 app tests passed". To boot a bounded framebuffer test type

  sh /mnt/emu boot

This uses THEA1200/Kickstarts/kick40068.A1200 by default. An optional
private Emu68/kick.rom overrides it. Emu68/df0.adf is an optional trusted
880 KiB read-only floppy. Without the disk expect the Kickstart prompt.
Look in Emu68/check.* for reports and Emu68/boot.*/screen.ppm
for the captured frame. Boot is headless and returns to the terminal.

  sh /mnt/emu live

Kickstart 39.106 and 40.68 start with the guest FPU disabled for old Exec.
Other versions, including 46.143, retain the normal guest FPU.

Live mode tries /dev/fb0. Audio and input are off unless selected through
M68060_PCM, M68060_KBD, M68060_MOUSE and M68060_PAD device paths. The loader
may filter environment variables. Try Ctrl-C in the terminal or F12 with
an external configured keyboard. Device permissions, keyboard HOME and
live playback need testing on the console. Use trusted software only.
Exit the terminal and shut down before removing the USB stick.
