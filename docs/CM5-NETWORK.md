# CM5 networking bring-up (WP86–WP93)

**Experimental.** Both build options default to off.
The target is a wireless BCM2712 D0 Compute Module 5 on the official IO
Board. Pi4000 owns the radio and runs lwIP. SMB works independently of the
Amiga stack. The optional [Amiga package](#amiga-networking-wp90wp93)
adds a SANA-II Ethernet interface for a guest TCP/IP stack and a Wireless
Preferences program for Workbench.

## Headless hardware results

An 8 GiB CM5 with no HDMI display booted over USB with read-only storage
and the IO Board fan enabled. The lab image supplied the CYW43455 files
from RAM. The first GB scan found five compatible networks. The driver
replaces the sample NVRAM MAC with a stable locally administered address
derived from the board serial. This can change an existing DHCP lease.

The access point was described as WPA3 Personal. The driver requests
WPA2-PSK and the firmware completed key exchange. DHCP and authenticated
controller traffic worked. This is consistent with transition mode.
WPA3-only SAE is unsupported. Some firmware commands needed retries
and the multicast list fell back to all multicast. Verify mDNS separately.
See [USB provisioning](Remote-Lab.md) for the temporary session procedure.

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
| WP86 | Firmware hashes, D0 kernel build, RSN selection | Repeat on other modules and regulatory domains |
| WP87 | WPA2 derivation, lwIP DHCP discovery, offer, request, ACK and second lease | RF loss and reconnect |
| WP88 | Save after association, temporary use, remount, corrupt data, four-profile eviction and forget | F11 input, cold eMMC boot and persistence |
| WP89 | Signed SMB2 with independent client, transfer ownership, 131,597-byte write, patch, rename, independent mtools comparison, remount, read and delete | Finder over WLAN, mDNS, disconnect during transfer, filesystem checks and performance |

The socket-pair test runs the SMB protocol and FAT code directly. It does
not exercise lwIP's TCP listener. The DHCP test uses the actual lwIP
client with synthetic Ethernet replies. Neither test establishes radio
operation or end-to-end throughput.

## Amiga networking (WP90–WP93)

### Install and use

Build Pi4000 with CM5_WIFI and the correct country as above. The guest
programs require a 68020 or later and AmigaOS 3.1 or later. Use the
Bartman Amiga GCC toolchain with its AmigaOS includes on PATH and Python 3.

```sh
bash tools/network/build.sh /tmp/pi4000-amiga
```

Copy the following three files to the corresponding directories on SYS.
Create missing directories first. Leave the test command and obj directory
on the Mac. To create a Workbench tool icon run `SYS:Prefs/Wireless ICON`
once in an Amiga Shell on a writable installation.

| File | Purpose |
|---|---|
| Devs/Networks/thea1200.device | Ethernet unit 0, MAC 02:54:41:12:00:01, MTU 1500 |
| Devs/NetInterfaces/TheA1200 | Experimental Roadshow DHCP configuration |
| Prefs/Wireless | Native Intuition window, also runs from the Shell |

Open Wireless, click On, wait for Ready and click Scan. Next cycles through
visible networks. Select the desired WPA2 network, then type the password
directly in the active window. Backspace edits it. Enter or Use submits
a session request. Save asks Pi4000 to remember it after association.
A blank password reuses a saved key. Click Forget twice to remove the
selected profile and turn the radio off. Escape closes the window.
Check the association state separately from the command acknowledgement.
Read-only boots keep changes in memory. The F11 controls use the same
profile store. Hold off on sharing a transfer volume while changing profiles.

Only run trusted guest software. A Wi-Fi build lets Amiga programs control
the radio, change profiles and initiate connections on the LAN. Password
entry is masked. The guest writes credentials through a write-only mailbox
and clears its input buffer. Pi4000 clears the mailbox after processing.
Saved network keys remain sensitive. No secret is returned by a status query.

### WP90 and WP91

Start one Amiga TCP/IP stack. For Roadshow try
`AddNetInterface DEVS:NetInterfaces/TheA1200` if startup has not already
added it. Check for 10.120.0.2/24, ping 10.120.0.1, then test a known LAN
host by address, DNS and an outbound TCP connection. The virtual gateway
and DHCP server operate even with the radio off, so a lease or gateway
ping alone cannot establish WLAN connectivity.

The virtual NIC uses aligned 32-bit accesses at $DE6000–$DE7EFF and two
16-frame queues. The VBlank handler receives up to four packets per tick.
The device supports cooked and raw reads and writes, broadcast, orphan
reads, abort, flush, online/offline events, global counters and capability
queries. It implements a subset of SANA-II. Multicast subscriptions, packet
filters, per-type accounting and full multi-client fan-out remain outside
this version. Use one stack per unit.

Pi4000 proxies IPv4 ARP and offers one private lease. The gateway forwards
DNS to the first host resolver. Outbound TCP, UDP and ICMP echo use 128
endpoint-specific translations with ports or identifiers 41000–41127.
Bindings expire after ten minutes idle for TCP or one minute otherwise
and reset on external address or resolver changes. Other inbound traffic
continues to lwIP. No port forwarding, IPv6, fragmented packets, IP options,
LAN broadcast bridging or access to the host's own IP through NAT.
Avoid upstream networks overlapping 10.120.0.0/24.

### WP92 and WP93

Wireless uses the Pi4000 control mailbox independently of the TCP/IP
stack. The device supports NSCMD_DEVICEQUERY and read-only wireless
queries for cached networks, current network and signal quality. Refresh
the cache with Scan in Wireless. Signal is the last scan RSSI, noise is
unavailable (zero). Current network details require a matching cached
SSID. The driver does not advertise key installation or association
options. Pi4000 handles WPA2 on behalf of both the Amiga and host services.

The [prism2v2 WirelessManager](https://aminet.net/package/driver/net/prism2v2)
probe opened the device and issued NSCMD_DEVICEQUERY ($4000), then returned
20 without requesting a scan. It cannot be used for association with this
version. Do not start WirelessManager for this interface. No password file
in ENV or ENVARC is required.

### Repeat the Mac tests

Use a local Kickstart 3.1.4 ROM and a small WP49 Workbench boot tree with
SetPatch, MMULib, 68060.library, LoadWB, Report, MakeDir, Assign and the
Workbench libraries. The test requires amitools (xdftool), the existing
Mac 68060 harness prerequisites and a new output directory per invocation.
The temporary disk and reports contain private installation data.

```sh
bash scripts/test-cm5-network.sh
bash scripts/m68060/test-host.sh
bash scripts/m68060/build-host.sh /tmp/net-host
bash tools/network/build.sh /tmp/pi4000-amiga
python3 -B tools/network/test.py /tmp/net-host/host "$ROM" "$BOOT_TREE" /tmp/pi4000-amiga /tmp/net-run
python3 -B tools/network/test.py /tmp/net-host/host "$ROM" "$BOOT_TREE" /tmp/pi4000-amiga /tmp/net-wm --manager "$WIRELESS_MANAGER"
```

The first guest run requires two successful MockNet reports and matching
framebuffers across a warm reset. Inspect frame.ppm for the preferences
window. The optional second run checks for the known WirelessManager
rejection with synthetic credentials. The simulator never connects to
the Mac network. MockNet requires the simulator flag before issuing commands.

Offline coverage includes actual guest requests, ARP, DHCP offer and ACK,
asynchronous read cancellation, oversize rejection, wireless queries,
mock save and forget, translation checksums and reverse matching, queue
limits and simulated echo through the actual lwIP interface. Roadshow
itself remains unverified. Hardware checks still include guest radio control,
keyboard and mouse interaction, icon creation, profile persistence,
Roadshow DHCP and DNS, real traffic alongside SMB, link recovery and load.
