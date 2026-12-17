# satip-axe

Linux 6.12 development branch for the STx7108-based IDL4K SAT>IP receivers.
The previous firmware and its build instructions are preserved on
`legacy-2.6`. See [published releases](https://github.com/timehlers/satip-axe/releases)
for existing firmware.

**[Flashing and recovery guide](FLASH-RECOVERY.md)**: identify the boot
slot, prepare USB recovery, back up data, install and verify firmware,
and distinguish ECC warnings from firmware and JFFS2 CRC errors.

**DiSEqC switching between satellite positions is untested.** Reception
tests used Astra 19.2°E only. Switching polarization and band on a Kathrein
EXR 1512 worked, but this does not verify satellite selection via committed
or uncommitted DiSEqC commands or Mini-DiSEqC (ToneBurst A/B).

## NAND health

After NTP synchronization the receiver checks once per UTC day whether
a firmware and data scan is due. No cron service or external host is required.
Configure a reachable time server with `NTPD_OPTS="-p 0.pool.ntp.org"`
or a local NTP server. The template comments this setting out. Without
a successful BusyBox ntpd update, no scheduled NAND checks run.
Set `NAND_CHECK_DAYS="30"` in the boot configuration (default 30 days,
1..999, 0 disables automatic checks). Missed scans run in the background
after synchronization. Automatic scans require writable JFFS2 data and
are skipped in recovery mode. Both firmware slots are read only.

`cat /mnt/data/satip-axe/nand-health` shows the last complete scan
(Unix timestamp, then FW1, FW2 and data). Check `logread | grep axe-nand` for
ECC and bad-block changes and CRC errors. ECC counts cover the entire
slot, including unused space. The scan does not identify the active slot
or perform repairs. An invalid unused slot can also trigger an alert.
Login, `axe-status` and `axe-report` show alerts from the last scan.
Read-only maintenance cannot update that file. Until a new scan completes,
previous warnings are historical, not instructions to repeat a repair.
Data alerts and firmware WARNING trigger a recheck at NTP sync on the next
boot if automatic checks are enabled and data is writable.

Manual `axe-nand check` or `axe-nand pages` (page diagnostics) does not
update the automatic schedule. Exit codes: 0 no critical errors (check
for corrected bits), 1 complete with
uncorrectable ECC or image errors, 2 incomplete or already running.

For read-only firmware diagnostics, run `axe-nand verify fw2` (or `fw1`).
After a CRC-checked baseline, two full-slot reads compare page contents,
presence of ECC corrections per page and spare-area layout. Exit 0 means
no mismatch observed, not necessarily zero corrections. Exit 1 indicates
a mismatch or unusable baseline; 2 means the check could not complete.

With /mnt/data already mounted read-only, `axe-nand verify data` previews
the data refresh plan without remounting or writing NAND. Allow about
60 MiB of free RAM. All three reads of good blocks must agree byte for
byte, including JFFS2 cleanmarker presence. A correction in any pass
selects the block. The summary after read 3 gives the cumulative count.
Success means a consistent plan, not a clean filesystem.

### Manual NAND refresh (experimental)

Firmware and data refresh tested on one IDL4K receiver. This is not
production validation. Do not use on a production receiver.
Verify an external backup and recovery access first. Stop services using
the data partition. Do not run other flash tools or remount during repair.
The normal halt, reboot, nandwrite2 and flash_erase commands share the
maintenance lock. This does not guard arbitrary raw MTD access or power loss.
Boot with WATCHDOG_RUNTIME="no" and check that the watchdog module is unloaded.
Power failure during erase or programming can destroy a whole 128 KiB block.
Only proceed on stable power. Commands require an interactive terminal and
typing REPAIR. Never schedule these commands.

* `axe-nand repair fw1` or `axe-nand repair fw2`: refresh affected image
  blocks only. Three full slot reads must agree byte for byte with the
  CRC-validated image and its unused suffix. Bad blocks, uncorrectable
  ECC or unexpected spare metadata prevent refresh. Corrections on image
  pages in any pass select the block, even if intermittent. Recheck data
  immediately before erase; rewritten blocks must read back without ECC
  corrections. Verify again afterwards.
* `axe-nand repair data`: sync and remount /mnt/data read-only without
  unmounting. Repeat the three-read plan, excluding reserved BBT blocks.
  Requires the matching FLEX refresh_data_v2 interface. Uncorrectable
  reads abort before erase. Recheck affected blocks, preserve JFFS2 cleanmarkers
  and require correction-free readback. This refreshes ECC, not JFFS2 node CRCs.
  FLEX blocks MTD reads during each erase/write and checks the read-only
  JFFS2 superblock. Older modules cannot refresh data. Leave the mount read-only
  and run `reboot` after success. No automatic reboot. On failure check the
  backup and recovery access before rebooting.

## Firmware updater (experimental)

Do not flash production receivers. The new `upgrade-fw` does not accept
the legacy single-file invocation or choose a default slot. Only use a
trusted SHA256 for the NAND image from `make release`, not a USB test file.
The digest checks integrity, not the identity of the publisher.

Read-only checks (substitute a verified slot name for SLOT):

```sh
upgrade-fw image FILE SHA256
upgrade-fw plan SLOT FILE SHA256
upgrade-fw verify SLOT FILE SHA256
```

`image` checks the RAM copy, header, CRCs, gzip stream and SH32 marker.
`verify` compares that image and the final page padding with the selected
slot, skipping bad blocks. It rejects even corrected ECC in the pages read.
`plan` checks prerequisites, not the existing image or boot selection. It requires
the maintenance conditions for writing: USB recovery boot, healthy writable
FLEX, no bad blocks in the target, runtime watchdog off, DVB loaded but
stopped (`axe-satip stop`) and read-only data (`axe-data ro`).

Only `upgrade-fw write SLOT FILE SHA256` programs NAND. It requires a TTY
and a second slot-specific confirmation. SLOT is fw1 or fw2. Determine
the inactive slot independently from the actual U-Boot environment; the tool
cannot identify it or change the boot selection. Verify recovery and backups
first. The updater erases **all 256 blocks of the selected 32 MiB slot**
before programming the first page. It does not preserve the previous image
or switch slots. Readback compares with the verified RAM copy.
On failure keep power connected, stay in USB recovery and do not boot the
target. There is no automatic retry or reboot.

## Reporting receiver problems

Run `axe-report` on the receiver while the problem is present, before
restarting anything. For switch or recording issues, start the following
on your computer, reproduce the problem within 30 seconds, then review
the file before sharing it:

    ssh root@RECEIVER axe-report --watch > axe-report.txt

Include the approximate sample number, expected and actual result, client,
cabling, switch/LNB model, satellite position, port and tuning parameters.
Do not post PINs, keys or your full configuration. The report includes
user-band assignments, IF frequencies and transport IDs, which may reveal
what was tuned. No upload, test tune or service restart is performed.

Adapter numbers start at zero. Switch ports start at one. Switch rc=0
means the transmitter completed, not that the switch selected the port.
Compare consecutive /proc/axe_flow samples: drained counts XP70 packets,
discarded includes retune boundaries, fast and fallback count packets on
the respective DVB paths, not successful client deliveries. Peak and full
refer to the DMA ring. Counters survive stop until the next LIVE session.
Kernel and syslog history can include older sessions or have rolled over.

## Native build

Build 100-rc3 is a [test image, not a release](RELEASE-CHECKLIST.md). Do not use
the legacy flash scripts or assume module compatibility with Stage 116.

Use a Linux host with GNU make, GCC, binutils, flex, bison, bc, Perl,
Python 3, patch, tar, xz, sha256sum, curl and the OpenSSL/libelf development
headers. For a release also install G++, Git, CMake, autoconf, automake,
libtool, pkg-config, gettext, gawk, rpcgen, kmod (depmod and modinfo),
tic, gzip and bzip2. Use a checkout path without whitespace. The tested
host toolchain is [Bootlin SH4 musl 2025.08-1](https://toolchains.bootlin.com/downloads/releases/toolchains/sh-sh4/tarballs/sh-sh4--musl--stable-2025.08-1.tar.xz).
No Docker, STLinux installation, root privileges or previous build is required.

```sh
make -j4 release
(cd out && sha256sum -c satip-axe-100-rc3-nand.fw.sha256)
python3 tools/check_image.py out/satip-axe-100-rc3-nand.fw
```

The build uses an existing `sh4-linux-gcc` and `sh4-linux-g++` on PATH
if available. Otherwise it downloads the Bootlin SDK above, checks its
SHA256 before extraction and installs it locally under `out/`. This
requires an x86-64 Linux host and the `file` utility. Run `make toolchain`
to prepare it separately. The archive is cached in `out/downloads/`.

The result is `out/satip-axe-100-rc3-nand.fw`, a gzip uImage with the initramfs embedded.
These checks cover the image format, not operation on hardware. The build
never flashes a device. Use `make kernel` for the kernel and modules only,
or `make kernel-config` to stop after configuration.

The build downloads Linux 6.12.122, verifies the archive, applies the patches in
`kernel/series` and creates `out/build/.config`. To use a local archive,
set `LINUX_ARCHIVE` to its absolute path. Start with a fresh `out/`
directory after changing patches or after an interrupted extraction.

The kernel build automatically extracts the XP70 transport processor firmware
from the original `firmware/idl4k-1.25.0.157.bin` carried over from
`legacy-2.6`. No separate STAPI installation is needed. The extractor checks
the image and embedded module SHA-256 hashes and all five section descriptors.
Run `python3 tools/verify-tp2.py` to print the section hashes independently.
The vendor image is a firmware source only; its Linux drivers are not installed.

The userspace recipes under `packages/` verify source archives against
`packages/sources` or check out exact upstream Git commits. Local changes
are applied during the build. USB firmware is pinned separately in
`configs/firmware.sha256`. Downloads are cached under `out/downloads/`.
Set JOBS to control parallelism inside each package (default 4).

For offline builds keep the entire `out/downloads/` directory, including
Git repositories with their hidden `.git` directories, firmware and the
Bootlin archive (unless the compiler is already on PATH). A normal build
uses the cache first. Use `make OFFLINE=1 -j4 release` or
`make OFFLINE=1 -j4 usb` to fail on missing inputs instead of downloading.
Plain `make` builds only the kernel and does not populate userspace sources.
For a clean rebuild copy only the cache into a fresh checkout.

Kernel and in-tree modules are under `out/build/`; the external FLEX and
watchdog modules are under `out/modules/`. Do not commit `out/`.
Check redistribution rights for the vendor image and derived firmware
before publishing a release.

## USB RAM test (no serial console required)

Run `make usb`. Extract `out/satip-axe-100-rc3-usb.zip` at the root of
the first partition of a separate empty FAT32 stick. Keep the filenames
`satip-axe-100-rc3-usb.fw`, `idl4k.scr` and `SHA256SUMS` unchanged.
Verify with `sha256sum -c SHA256SUMS` from the stick. Do not add the NAND image.
On IDL4K units configured to run updatefw before booting NAND, cold boot
with the stick in USB0. The script loads the test kernel into RAM, without
saving the U-Boot environment or programming either NAND firmware slot.

USB boots use the existing NAND settings and SSH keys. As on NAND boots,
the data filesystem mounts read/write after successful FLEX and BBT checks.
Changes under /mnt/data persist across reboots. Both boot paths expose all
five MTD partitions writable after validation, as in the legacy firmware.
Only data is mounted. No firmware slot is flashed automatically. Check
axe-data status for data_rw=Y, all_rw=Y and a writable mount. Use axe-data
ro for backups; this remount does not write-protect raw MTD devices.
At boot and on hotplug both USB ports mount supported filesystems read/write
under /media/LABEL (spaces become underscores). Missing, unsafe or duplicate
labels fall back to the device name, e.g. /media/sda1. FAT uses umask=0.
Local mounts retain nosuid,nodev,noexec. USB0 is not exported over NFS.
Ordinary media never supply SSH keys, boot flags or configuration overrides.
Use `axe-media eject sda1` (adjust device name) before removing a stick.
Check `axe-status`, `axe-data status` and `axe-satip status` over SSH.
Before testing, identify the NAND slot selected by U-Boot and keep a
known-good USB recovery stick available. Only fall back to a cold boot
without the stick if the selected NAND image is known to boot. A healthy
other slot does not establish which one U-Boot will load. The watchdog
does not cover the bootloader.

## Upgrading from Linux 2.6

Before trying USB boot, check access on the **old** firmware. The new
Dropbear accepts keys only. A successful password login or a key installed
only in RAM is not enough. In `/etc/sysconfig`, verify:

- `authorized_keys` contains your public key. Use a root-owned regular file
  with mode 0600 or 0644, not a symlink.
- At least one valid `dropbear_{ed25519,ecdsa,rsa}_host_key` exists as a
  root-owned regular file with mode 0600. Do not share the private key.
- Use `DROPBEAR="yes"`. No password, Telnet or FTP fallback is provided.
  Without readable NAND keys, ordinary USB media cannot restore SSH access.

Both CFGVER 15 and 20 can boot directly. No conversion is required.
The loader reads literal settings, not shell commands. On invalid network
configuration it tries DHCP; check the lease if the static address is absent.
The version 20 template is not installed automatically. Unlike the legacy
defaults, it leaves minisatip, OSCam and cron disabled.

**Review custom startup tasks before enabling them.** Both USB and NAND
boots use the same persistent settings. The following switches are off by
default on CFGVER 15 and 20. They take effect after reboot, not during
watchdog recovery. Never enable old scripts that load 2.6 drivers.

- Set `CROND="yes"` and `CRON_IMPORT="yes"` to copy
  `/etc/sysconfig/crontabs/root` into RAM at startup. Use standard
  five-field schedules, not `@reboot`. Edit the NAND file for permanent
  changes; `crontab -e` edits only the RAM copy. Without import, crond
  starts with an empty list.
- Set `BOOT_HOOKS="yes"` to allow the following root shell scripts:
  `EARLY_CUSTOMD="/etc/sysconfig/early-customd"` after module setup and
  before networking, and `CUSTOMD="/etc/sysconfig/customd"` after network
  setup and USB discovery, before SSH. DHCP may still be pending. If
  CUSTOMD is absent, an owner-executable `/etc/sysconfig/localboot` runs
  instead. Use `CUSTOMD=""` to suppress this fallback. Hooks run in a
  separate shell with a 15-second timeout; they cannot change init's
  environment. A failed hook does not abort boot.

The NAND configuration must still match the boot snapshot. The config,
scripts, crontab and containing directories under `/mnt/data` must be
root-owned, not symlinks and not writable by group or others.

For an optional preview during read-only maintenance, run
`axe-config-migrate`. It rejects shell blocks and duplicate assignments,
checks the boot parser output and writes only a temporary preview.
It does not check SSH keys or test services. Keep a private external backup.

## Runtime notes

- Interactive ash stores up to 255 history entries in /root/.ash_history
  in RAM. Reconnecting can recall commands; reboot clears the file.
  Keep secrets out of command lines and do not share the history.
- The minisatip status page is at http://RECEIVER:8080/status.html.
  The `-p` option advertises a URL, not a generated channel list. For
  `-p http://<eth0-IPv4>/playlist` (optional explicit port 80), provide
  `/etc/sysconfig/playlist` as a regular, non-symlink M3U file (first line
  `#EXTM3U`, at least one entry, max 1 MiB). Run `axe-satip restart` after
  edits when idle. Only this RAM snapshot is served, without authentication;
  never include credentials. No /media share. Without a usable file the URL
  is still advertised but no listener starts. External URLs are passed through.
  The launcher serves the upstream files in /usr/share/minisatip/html.
  The default binary is /sbin/minisatip; pinned overrides still run in RAM.
- OpenSSL 3.5.10 is a standalone static CLI, not a system CA bundle.
  The boot clock service still uses BusyBox ntpd, not chronyd.
- The STx7108 idle workaround is built into the kernel. Linux 6.12.122
  replaces the old board-specific stmmac RX changes with its upstream RX
  path. Verify Ethernet throughput and errors on hardware.
- minisatip 2.0.227 uses Linux DVB, SRT (without encryption) and libdvbcsa.
  Recheck quad reception and retunes before using it for recordings.
  The legacy setting `STV6210_BAMP="16dB"` controls STV6120 baseband gain
  on all four paths at module load. Use 0 to 16 dB in 2 dB steps. As in
  build 25, odd values round down and an omitted setting defaults to 16 dB.
  Check `/sys/module/idl4k_nim/parameters/bamp_db` for the selected value.
  Without `-u`, `-j` or `-Q` in `MINISATIP_OPTS`, the launcher assumes four
  independent universal LNB feeds. Experimental `-Q` / `--quattro` fixes
  inputs 1..4 to HH, VH, HL, VL respectively (18/13/18/13 V, tone on
  inputs 1 and 2). All four stay powered while the service is active.
  The launcher consumes this option; the driver routes each tuner to the
  requested plane. Only one satellite position is supported in this mode.
  SAT>IP fe=1..4 maps to adapter 0..3. Check `axe-satip check` and
  `cat /proc/axe_sec`: direct mode reports four requested voltages and a
  high-band mask (bit 0 = adapter 0). These are not electrical measurements.
  Single-cable installations must explicitly configure quad EN50494 (`-u`)
  or JESS (`-j`); there is no implicit 1210/1420/1680/2040 MHz fallback.
  JESS entries use
  adapter:slot-MHz with an optional -PIN (1..255). As with upstream
  minisatip, the PIN is visible in process arguments and may appear in
  verbose logs. Omit it for unprotected user bands.
  On a USB test boot with idle LIVE, axe-satip jess-test restarts minisatip
  with the explicitly configured user bands in JESS mode for this run only.
  Use axe-satip live to return to the stored configuration. With MINISATIP="yes", autostart and
  restart enable the live transport path as well as the daemon.
- OSCam is opt-in. Supply your own `/etc/sysconfig/oscam/oscam.conf`,
  set `OSCAMD="yes"` and include the matching DVBAPI endpoint in
  MINISATIP_OPTS (e.g. `-o 127.0.0.1:9000`). No default password is installed.
- Set `NFS_SHARE="server:/export"` for the optional NFSv3 mount at
  `/mnt/mnt`. Without it the client mount is disabled.
- Chrony is included for manual use. BusyBox ntpd remains the default
  clock service; do not run both daemons simultaneously.
