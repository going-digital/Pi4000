# Signed CM5 trial deployment over Wi-Fi (WP118)

This opt-in receiver extends the [managed lab](Remote-Lab.md). One USB
installation replaces the default **selection** with a deployment-capable
recovery image. Subsequent Wi-Fi uploads can replace only the trial file.
Keep the fan connected, J2 removed and a dedicated supply attached for
normal use. Use a trusted lab LAN. Do not expose the service to the internet.

## Trust and scope

The Mac holds an Ed25519 signing seed and a separate controller key.
Anyone with both can install privileged bare-metal software. Keep them
outside the repository, backed up securely, with mode 0600. Only the
public verification key and the existing lab credentials go on eMMC.
Physical access to storage or a compromised kernel can change these files.
This is a development workflow without hardware secure boot, version
enforcement or protection against a malicious signed kernel. A signed
kernel must be trusted to respect the storage and watchdog rules.

The existing HMAC authenticates the complete upload packet. Upload data
uses XChaCha20-Poly1305 with random 24-byte nonces, the packet header as
associated data and a separate key derived from the controller key.
Ordinary controller traffic remains visible. An Ed25519 signature binds
the manifest to the current session and sequence at upload start. A second
signature covers the persistent manifest, which includes a format/target
identifier, size and SHA-256 over the kernel padded up to the last sector.
The last sector holds the manifest and signature. Read-back verification
precedes commit of the first sector. Trial selection verifies the full
slot again. The receiver accepts one controller at a time.

A partial transfer can invalidate the previous trial. Re-run upload from
the beginning. Firmware and fallback files are separate. No remote path,
partition, arbitrary sector address or boot configuration is accepted.
Normal filesystem writes remain blocked. The deployment exception requires
an offline-created, contiguous 8 MiB FAT32 file named WP118.IMG on the
first MBR partition, with two matching FAT copies and the Pi4000 data
partition second. Use a healthy filesystem. Keep the slot separate from
other files and do not modify it while the board runs.

## Build and provision once

Use a Python virtual environment with PyNaCl. Commands assume the repo
root, a working WP117 eMMC installation and the UK regulatory domain.
Replace GB with your local code.

```sh
python3 -m pip install PyNaCl==1.6.2
export PI=5 PI4000_LAB=ON CM5_STORAGE_RO=ON CM5_IO_FAN=ON CM5_WIFI=ON
export CM5_WIFI_COUNTRY=GB CM5_USB_SERIAL=ON CM5_PERF=ON
CM5_LAB_ROLE=recovery CM5_DEPLOY=ON bash scripts/build-kernel.sh
cp work/build/Emu68-pi5.img deploy.img
CM5_LAB_ROLE=trial CM5_DEPLOY=OFF bash scripts/build-kernel.sh
cp work/build/Emu68-pi5.img trial.img
python3 -B tools/lab/test_deploy.py trial.img
SIGN="$HOME/.config/pi4000/cm5-sign.seed"
python3 tools/lab/deploy.py --signing-key "$SIGN" keygen
mkdir initial
python3 tools/lab/deploy.py --signing-key "$SIGN" prepare initial trial.img
```

Generate the key only once. With power off, fit J2 and use USB storage
mode. Identify the actual eMMC by size and device, especially with an
NVMe boot volume attached. Copy initial/p4sign.pub to the Pi4000 **data**
volume root, and initial/wp118.img and deploy.img to the **boot** root.
Keep recovery.img and trial.img intact. Save config.txt and tryboot.txt
as cfg117.txt and try117.txt. Change only the active kernel lines in
tryboot.txt to `kernel=wp118.img` and config.txt to `kernel=deploy.img`.
Verify the Mac copies and safely unmount both volumes. Keep power on.
With the Raspberry Pi Linux USB gadget, flush pending writes on the
gadget itself with sync and verify the files from read-only mounts there
after the host has released them. A Mac read-back alone missed a lost
write in testing. Check the two kernel lines and SHA-256 hashes against
the originals. Use filefrag on the gadget to confirm exactly one extent
for wp118.img. If necessary, make another copy on the boot volume while
keeping the fragmented copy allocated, then select the contiguous one
after comparing bytes. Only one system should mount the volumes at a time.
Unmount the gadget-side volumes and sync before disconnecting power.
Remove J2 while unpowered. To revert,
restore both saved text files via USB storage mode.

## Deploy a new build

For the automated benchmark workflow, use [WP119–121](CM5-Benchmarks.md)
instead of the manual commands below.

Build a new managed trial, then use its actual image path. Set BOARD to
the address of the paired CM5. Stop other controllers first.

```sh
KEY="$HOME/.config/pi4000/cm5.key"
SIGN="$HOME/.config/pi4000/cm5-sign.seed"
python3 tools/lab/deploy.py --signing-key "$SIGN" upload --host "$BOARD" --key "$KEY" trial.img
python3 tools/lab/controller.py --host "$BOARD" --key "$KEY" trial
# Wait for the trial to join, then maintain its lease or run check_rollback.py.
python3 tools/lab/controller.py --host "$BOARD" --key "$KEY" watch 120
```

A successful upload leaves recovery running. Trial boot is a separate
operation. Once in a trial, return to recovery with reboot or let the
watchdog lease expire. Recovery never promotes the trial to the default.

## Hardware validation

The test used an 8 GiB CM5 on the official IO Board with a dedicated
supply, fan, 32 GB eMMC and NVMe attached. Neither HDMI nor a Mac USB
connection was present for the deployment. The boot FAT volume had
four fewer sectors than its partition. The receiver uses the smaller
filesystem size. The initial fragmented file required reallocation.

The deployment receiver rejected an unpaired signing key. It accepted
5,804,064 bytes over Wi-Fi in 33.9 seconds including read-back. The
padded digest matched the host fixture. The initial signed slot used
trial/831fa33. After the upload, a one-shot boot identified trial/bcb6e82
and captured the same Workbench pixels as the earlier reference. A remote
reboot returned to recovery/bcb6e82+deploy1 at 38.9 °C without throttling.
These labels reflect the checkout used for the pre-commit builds. Use
the signed image digest for artifact identity. Interrupted transfers
and corruption were exercised on the Mac fixture only.
