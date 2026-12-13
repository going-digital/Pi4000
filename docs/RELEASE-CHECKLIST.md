# Checklist before every build that goes to a tester

Every change that touches what the Amiga sees (drives, boot, ROM modules,
patches of AmigaOS functions, RTG, files written to the user's disks) is
walked through this list **before** an image is built and sent. The answer to
each line is written down in the commit message or the change log, not just
thought about. If a line cannot be answered without hardware, say so in the
message to the tester instead of guessing.

## Start-up situations

- [ ] No drive at all, only the Kickstart: the Kickstart must show its
      "insert disk" screen – no Shell, no hang, no requester.
- [ ] Only a floppy (ADF).
- [ ] One HDF with one partition; one HDF with several partitions.
- [ ] Folder drives only; folder drives plus HDFs (names DH0/DH1 clashing).
- [ ] Kickstart 3.1 (512 KB), Kickstart 3.2 (1 MB), built-in AROS.
- [ ] Workbench 3.1, OS 3.9 (SetPatch resets the Amiga once early on),
      OS 3.2.
- [ ] A second start after an Amiga reset (Ctrl-Amiga-Amiga) and after
      the menu's reset – ROM modules run again.

## Things Pi4000 does by itself

- [ ] Does it only act when it is needed, and leave a working setup alone?
- [ ] Does it ever write to the user's disks? Then: only after the start is
      over (BMHD_MT_OK), never on floppies, never on drives it did not boot
      from, and every write is in the log.
- [ ] Can the user's disk still be used in WinUAE afterwards?
- [ ] New drives, volumes or icons: can they become a boot drive? (Boot
      priority -128 = never; such nodes are added without our boot board.)
- [ ] Patched AmigaOS functions (SetFunction): every register the caller
      expects is kept; the patch works under Kickstart 3.1 and AROS.

## Settings

- [ ] Every menu setting the change touches survives: a restart, switching
      the HDF, switching the language, a new image on the card.

## Before sending

- [ ] Built from a clean tree; the 68k driver rebuilt if `tools/bmhd` changed.
- [ ] What could not be tested here is listed for the tester, plainly.
- [ ] The release text starts with the log note.
