# CM5 machine profiles and CPU selection

Open **F11 → System**. Standard USB keyboard Home (usage 0x4A) and Ctrl+Esc also open settings. The original TheA1200 keyboard's special button still needs a hardware report capture.

![System menu rendered by the Apple silicon regression test](images/cm5-profiles.png)

## Manage machines

- **Save copy** takes a snapshot of the current machine settings, including pending display, chipset, CPU, joystick and drive changes. Type 1–16 letters, digits, hyphens or underscores. Backspace edits, Esc cancels, and Enter creates the copy. Duplicate names are refused case-insensitively. The running machine stays selected.
- **Profile** browses the available .uae files with Left/Right. A star marks a different selection. Enter twice discards pending edits and restarts into that profile. Moving away cancels the preview. The other rows continue to describe the current machine until reboot.
- **Save** updates the active file and global preferences. Confirm the restart when indicated. Finish Amiga file operations first. Switching profiles does not copy ROMs, disk contents or save states. Profiles can refer to the same writable media.
- **CPU** selects 68040 JIT, 68060 JIT with MMU, or 68060 Hybrid. A star means pending. Save to change CPU after installing the kernel set below. The CPU speed row controls the execution budget separately. Use separate save states for each CPU.
- **Chipset** selects AGA, ECS or OCS. The JIT core distinguishes Agnus and Denise IDs and restricts extended registers, including DIWHIGH and extended blitter sizes in OCS mode. These are register compatibility modes. The separate cycle-driven 68000 test machine is outside this selector.
- In **F11 → Drives**, press Enter on DH0–DH3 for the hard drive browser. In **F12** use 1–4 for connected drives. In either file list, press A–Z repeatedly to cycle through matching initials or Shift+Up/Down to jump ten entries. Enter selects, Esc backs out. ADF insertion and ejection update only that floppy entry on disk.

The data volume holds up to 16 recognised profiles in `amiga/config`, including the A4000 fallback. Files must be nonempty text, up to 39 KiB, with the naming rules above and a .uae extension. The active filename lives in `amiga/dat/bm-amiga.ini` under `profile`. An absent profile falls back to A4000. Machine settings include `bm_cpu=68040`, `68060` or `hybrid`. Older profiles without that key keep the running CPU. UAE cpu_model and fpu_model alone cannot switch kernels. Boot never automatically switches kernels in response to a data file. Global settings such as speed limits, mouse speed, audio, language and floppy turbo remain shared.

## Optional CPU package for a standalone CM5

Only use trusted local builds. This is for a normal writable standalone boot. **Keep the managed Wi-Fi recovery/trial installation separate.** Lab, job and storage-read-only kernels cannot switch the boot image. A single kernel can still use profiles for its own CPU.

Build all three from the same revision with the same board options. The commands below use the CM5 IO Board fan. Use the existing [CM5 toolchain](CM5.md) and a new output directory.

```sh
set -e
mkdir -p work/cpu
for tag in 040 060 hyb; do
    strict=OFF
    hybrid=OFF
    case "$tag" in
        060) strict=ON ;;
        hyb) hybrid=ON ;;
    esac
    PI=5 CM5_IO_FAN=ON CM5_68060="$strict" CM5_060_HYBRID="$hybrid" bash scripts/build-kernel.sh
    cp work/build/Emu68-pi5.img "work/cpu/$tag.img"
done
python3 scripts/cm5-cpu-pack.py work/cpu/040.img work/cpu/060.img work/cpu/hyb.img work/cpu/pack
```

1. Preserve the working standalone boot files and config.txt. Use an unmodified compatible Kickstart and the [appropriate CPU support libraries](68060.md).
2. Copy cpu040.img, cpu060.img, cpuhyb.img and cpu.txt from the pack into the boot partition root. Verify copies. The pack starts on 040.
3. Append the contents of append-to-config.txt once at the end of the existing config.txt. Keep LF endings, the old default kernel entry and the device tree and initramfs settings. The extra [CM5 conditional section](https://www.raspberrypi.com/documentation/computers/config_txt.html) includes cpu.txt.
4. On hardware, verify cold boot to 040, then switch to 060, Hybrid and back. Verify the CPU in Workbench, the active profile after a cold boot, all four floppy positions, audio and independent drive selections. Test with a disposable data copy.
5. To revert, remove the appended section offline and restore the original boot settings.

Before a CPU change Pi4000 checks the existing selector, the requested file and its model and length footer. It updates the fixed-length selector and reads it back before rebooting. These checks identify package mistakes and truncation. They do not authenticate firmware or provide power-loss recovery. An interrupted write can require offline repair. “CPU image unavailable” indicates an incompatible installation or image. Error -9 means selector write/read-back failure, -10 means remount failure, and -11 means pending floppy writes could not be flushed. Stop and check storage before retrying.

## Validation

Run `scripts/test-machine-profiles.sh`, `scripts/test-cm5-hid.sh` and `scripts/test-cm5-platform.sh`. The profile script uses Apple silicon for the real F11/F12 input and software rendering test. Set MENU_PREVIEW to a .ppm path to save the test frame. FAT and boot media in that host test are simulated. The physical keyboard button, firmware boot selection and actual eMMC persistence require the CM5 follow-up above.
