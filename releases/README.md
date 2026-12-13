# Release notes

One text per version (`vX.XX.md`), ready to copy into a GitHub release. Each
text holds what is new in that version and the installation. Release notes
from v1.30 on are in English, older ones in German. The list of all changes is
in [docs/CHANGELOG.md](../docs/CHANGELOG.md).

Before any image goes to a tester, the change is walked through
[docs/RELEASE-CHECKLIST.md](../docs/RELEASE-CHECKLIST.md) (no drive, floppy
only, AROS, Kickstart 3.1, OS 3.9, settings that must survive ...).

Every release text starts, right below its title, with this note:

> **Having a problem?** Make an empty file named `log.txt` in the folder
> `amiga/sys` on the SD card (drive PI4000), start Pi4000 and reproduce the
> problem. Then post the file in a new issue on GitHub:
> https://github.com/simplemusic-repo/Pi4000/issues – with a short description
> of what you did and what happened. Delete `log.txt` again afterwards; while it
> exists, Pi4000 keeps logging.
