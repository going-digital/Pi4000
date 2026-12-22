# CM5 networking bring-up (WP86–WP89)

**Experimental, tested offline only.** Both build options default to off.
The target is a wireless BCM2712 D0 Compute Module 5 on the official IO
Board. Pi4000 owns the radio and the IPv4 stack. This does not yet give
Amiga programs sockets or SANA-II. No guest driver is required for SMB.

## First boot with read-only storage

Use a local two-letter regulatory country code. GB below is an example.
The build refuses an empty or malformed code. The firmware must accept it.

```sh
python3 scripts/check-cm5-wlan.py
PI=5 CM5_IO_FAN=ON CM5_WIFI=ON CM5_WIFI_COUNTRY=GB CM5_STORAGE_RO=ON \
  CM5_USB_SERIAL=ON bash scripts/build-kernel.sh
```

Use the resulting kernel in a USB RAM boot with J2 fitted. The data
volume needs the existing Pi4000 files in `amiga/wlan`. The image builder
already copies them. Check a staged directory with
`python3 scripts/check-cm5-wlan.py /path/to/amiga/wlan`. The expected
files are `43455.bin`, `43455.txt` and `43455.clm_blob`. Keep the licence
with them. The checker compares the files to the pinned distribution in
[image/wlan](../image/wlan/LICENCE.txt). Physical compatibility of the
minimal firmware still needs confirmation.

1. Check fan tach and eMMC reads before enabling the radio. Allow at
   least nine seconds for the storage and network services to initialise.
2. Open F11 → WLAN → Network. Watch the serial console for the SDIO2
   clock, CMD5 OCR, chip ID, firmware load, CLM approval and scan count.
   A missing or implausible controller clock stops initialisation.
3. Select an advertised WPA2-Personal network with CCMP. Enter the
   passphrase on the local keyboard and press F1 for session use.
   Check for a DHCP address and compare it to the router lease.
4. Check another scan, link loss, reconnection, a second lease and
   radio off. Check that Workbench, storage, HDMI audio and the fan
   continue to work. Verify neither HTTP nor SMB is listening.
5. Repeat with the normal USB host build and a writable test volume
   before relying on saved settings. No EEPROM update is needed.

The BCM2712 path uses the SDIO2 window mapped at 0xf2300000, GIO 30–35
and WL_ON on GIO 28. It reuses the timed power sequence, polled SDIO
driver and firmware uploader. It avoids legacy Pi GPIO and eMMC clock
changes. Verify pin setup, actual SDIO frequency, board-specific MAC,
both bands, recovery from missing firmware and coexistence with eMMC
on the board. The D0 check identifies the silicon revision only.

## Connection preferences

The initial scope excludes open networks, hidden SSIDs, WPA3-only,
enterprise authentication and mandatory protected management frames.

- The keyboard layout follows the existing menu (US for English).
  Entry starts masked. Tab toggles visibility and Esc cancels.
- Enter remembers a successful association. F1 uses the supplied key
  for this connection only. On read-only builds nothing is saved.
- For an already saved SSID, leave the password blank and press Enter
  to reuse the key. Supplying a replacement does not overwrite the
  saved key until a new association succeeds.
- Del in the password dialog forgets that SSID and powers Wi-Fi off.
  Switch it back on to try the next saved network.
- Four profiles are kept in most-recently-connected order. A fifth
  replaces the oldest. The WLAN driver retries a lost link and the
  manager rotates saved profiles after 30 seconds idle without a link.

The CM5 ignores legacy `wlan.txt`. It stores SSIDs and WPA2 PMKs in
`amiga/dat/cm5wifi.bin`, outside the SMB share and normal AmigaDOS
folder mounts. **PMKs grant network access. They are not encrypted at
rest.** The SHA-256 checksum and readback check detect corruption, not
tampering. A power loss during rewrite can lose the profile file. A
failed check disables automatic connection. Use F1 for temporary access
on removable or shared media. Legacy credentials are not removed.

## Session-only file transfers

```sh
PI=5 CM5_IO_FAN=ON CM5_WIFI=ON CM5_WIFI_COUNTRY=GB CM5_SMB=ON \
  bash scripts/build-kernel.sh
```

SMB needs writable storage. Wi-Fi alone starts no file server. After DHCP,
select F11 → WLAN → Sharing, enter a separate 12–63 printable ASCII
character password and press Enter. Use a fresh password on a trusted LAN.
No default password or guest access is enabled. The server uses NTLMv2
and requires signed SMB2. File contents are **not encrypted**.
No HTTP file page, WS-Discovery or LLMNR service is started.

In Finder use Go → Connect to Server and `smb://thea1200plus.local/amiga`
or substitute the displayed IPv4 address. Select Registered User and use
`amiga` as the user name. The existing server authenticates using one
shared password, without individual accounts. Only `xfer` is listed.
Pi4000 creates the folder in `amiga/hdd` if absent. Select Sharing again
to close sessions. Losing the wireless link also clears the password.

**Transfer ownership explicitly.** Eject the Finder share and turn sharing
off before attaching `xfer` as an AmigaDOS folder drive from the Drives
menu. Use a spare drive slot and preserve the Workbench boot drive.
After changing mounts, restart the emulated machine as required by the
menu. Detach the folder before starting another SMB session. Sharing is
refused while the folder or a contained image is mounted. Concurrent
access to the same filesystem tree is deliberately excluded.

## Mac regression suite

Install mtools, a C compiler and Python `smbprotocol` (tested with 1.18.0).
Run `bash scripts/test-cm5-network.sh`. The tests use an in-memory Ethernet
adapter, a local socket pair and a temporary 64 MiB FAT32 partition.
They do not open a LAN listener or use a physical disk.

| Work package | Offline coverage | Remaining hardware checks |
|---|---|---|
| WP86 | Firmware hashes, D0 kernel build, RSN selection | Radio power, SDIO, upload, scan and MAC |
| WP87 | WPA2 derivation, lwIP DHCP discovery, offer, request, ACK and second lease | Association, key exchange, RF loss and reconnect |
| WP88 | Save after association, temporary use, remount, corrupt data, four-profile eviction and forget | F11 input, cold eMMC boot and persistence |
| WP89 | Signed SMB2 with independent client, transfer ownership, 131,597-byte write, patch, rename, independent mtools comparison, remount, read and delete | Finder over WLAN, mDNS, disconnect during transfer, filesystem checks and performance |

The socket-pair test runs the SMB protocol and FAT code directly. It does
not exercise lwIP's TCP listener. The DHCP test uses the actual lwIP
client with synthetic Ethernet replies. Neither test establishes radio
operation or end-to-end throughput.
