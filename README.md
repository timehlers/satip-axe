# satip-axe

Linux 6.12 firmware for STx7108-based IDL4K SAT>IP receivers.
The previous firmware and its build instructions are preserved on
[`master`](https://github.com/timehlers/satip-axe/tree/master). See [published releases](https://github.com/timehlers/satip-axe/releases)
for existing firmware.

## What changed since Linux 2.6

This port was developed with AI assistance for driver analysis, implementation,
test tooling and documentation. The [release checklist](RELEASE-CHECKLIST.md) distinguishes host
simulations from tests on receivers and lists the remaining hardware checks.

**Updated platform.** The firmware moves the IDL4K from Linux 2.6.32 to
6.12.122 on SH4. It builds the kernel, initramfs and userspace together
and runs minisatip 2.0.227 against the Linux DVB API. See
[upgrading from Linux 2.6](#upgrading-from-linux-26) for legacy configuration support.

**New on these receivers.** Each of the four DVB-S/S2 tuners appears as
`/dev/dvb/adapter0` through `adapter3`. Applications tune via `frontend0`,
select PIDs with `demux0` and read the transport stream from `dvr0`.
The driver handles tuning, lock changes, PID filters and stream boundaries
on retune. With minisatip disabled, `axe-satip board` lets a native DVB
application use the hardware directly. This mode is experimental: use
individual PIDs, not a whole-multiplex filter. VDR is not yet validated.

The new driver manages independent feeds, a Quattro input matrix and
shared SCR/JESS inputs. It parks unused reception paths while peers
continue streaming and supports full standby after the last frontend
closes. Other additions include optional DMA continuity counters,
NAND health checks and a USB test image with a runtime watchdog.

**Known issue after power-up.** On one Unicable setup, clients saw brief
transport stream continuity gaps on FE1 and FE2 after power was restored.
This occurred with both RC20 and Jalle19. The cause is unknown. When
reporting gaps, please include the time since power-up, frontend start
order and user band assignments. See the [cold-start comparison](RELEASE-CHECKLIST.md#rc20-cold-start-comparison).

**What is no longer needed.** The receiver no longer loads the proprietary
STAPI, `axe_fe`, `axe_dmx` or `axe_dmxts` Linux modules. Applications do not
need the old AXE-specific tuner interface or a SAT>IP round trip to use
local tuners. The XP70 transport processor still needs vendor firmware;
the [build](#native-build) extracts it from the supplied image.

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
New configurations use Google Public NTP (`NTPD_OPTS="-p time.google.com"`).
Replace the hostname with a local NTP server or comment out the line to
disable synchronization. Existing configurations are not changed. Without
NTP, one background scan runs at boot. With NTP configured, the same
fallback runs if synchronization has not succeeded after five minutes.
Cron still waits at most 30 seconds. If time becomes available before
the fallback, the normal interval applies, even for a critical slot.
The undated report stays in RAM (`last_scan=boot`); it never overwrites
the dated NAND record. Late synchronization resumes scheduling without
repeating the scan that UTC day.
Set `NAND_CHECK_DAYS="30"` in the boot configuration (default 30 days,
1..999, 0 disables automatic checks including the boot fallback). Missed scans run in the background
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
With synchronized time, warnings alone never shorten the configured interval.
On writable data, a confirmed repair records a pending recheck before
the first erase or read-only remount. A completed, persisted scan clears it.
Firmware repair requests an immediate refresh; data repair requires reboot.
Starting with build 101, a confirmed Linux firmware update also queues a
recheck before erasing. The next eligible boot checks NAND regardless of
the normal interval. Explicitly disabled automatic checks remain disabled.
If data was already read-only, no persistent request can be recorded.
After such maintenance or a firmware update, run `axe-nand-health --refresh`
once data is writable and time is synchronized.

Manual `axe-nand check` saves a complete report to writable NAND data
when the clock is synchronized. The next automatic interval starts from
that scan. Otherwise the report stays in RAM. Use `axe-nand check --ram-only`
to avoid storing the report or changing the schedule.
`axe-nand pages [fw1|fw2|data]` prints diagnostics without
remounting anything. Use `axe-nand pages data` to inspect a live data
partition. Unlike `verify data`, `repair data` handles the read-only
remount after confirmation and leaves it in place until reboot.
Exit codes: 0 no critical errors (check
for corrected bits), 1 complete with
uncorrectable ECC or image errors, 2 incomplete or already running.

For read-only firmware diagnostics, run `axe-nand verify fw2` (or `fw1`).
After a CRC-checked baseline, two full-slot reads compare page contents,
presence of ECC corrections per page and spare-area layout. Exit 0 means
no mismatch observed, not necessarily zero corrections. Exit 1 indicates
a mismatch or unusable baseline; 2 means the check could not complete.
An ECC-only difference still returns 1 for strict comparison, but the
corrected bytes agree. Only consider refresh after a complete check with
no unsafe reads. Repair runs its own checks before writing.

With /mnt/data already mounted read-only, `axe-nand verify data` previews
the data refresh plan without remounting or writing NAND. Allow about
60 MiB of free RAM. All three reads of good blocks must agree byte for
byte, including JFFS2 cleanmarker presence. A correction in any pass
selects the block. The summary after read 3 gives the cumulative count.
Success means a consistent plan, not a clean filesystem.

### Shutdown

Use `halt` or `reboot`. Both wait for the NAND maintenance lock, then send
SIGTERM and allow five seconds before SIGKILL. Finish recordings first.
The invoking SSH session is kept until the cleanup attempts finish.
The receiver tries to stop DVB, sync storage and unmount filesystems,
including NFS. Errors and timeouts are reported but do not cancel shutdown.
Unsaved data may be lost. An SSH disconnect alone does not confirm a halt.

### Manual NAND refresh

If a current check reports correctable ECC errors, `axe-nand repair`
can refresh the affected blocks in `fw1`, `fw2` or `data`. It cannot
recover uncorrectable data or replace a corrupt firmware image.

Verify an external backup and recovery access first. Stop services using
the data partition. Do not run other flash tools or remount during repair.
The normal halt, reboot, nandwrite2 and flash_erase commands share the
maintenance lock. This does not guard arbitrary raw MTD access or power loss.
Run `axe-nand preflight` for the maintenance checks without a scan or write.
With a healthy AXE runtime watchdog, a normal repair request stops and
explains how to opt in. Never kill the feeder: the hardware can reset
the receiver in the middle of an erase.

* **Temporary watchdog pause (repair only)**: first run `axe-nand test-watchdog`
  on supervised hardware. Type `PAUSE` for a 17-second pause and a 20-second
  feeder check without writing NAND. Only after a pass, use e.g.
  `axe-nand repair fw1 --pause-watchdog`. The REPAIR prompt also authorizes
  the pause. The driver restores supervision after each block or on last
  close. No new block starts after five minutes. A hung block has no
  forced timeout: resetting mid-write could destroy it. Configuration is
  unchanged. Data repair still requires a reboot.
* **Maintenance boot**: note the original setting and boot image. Use
  standard USB (not USB-WDT) with `WATCHDOG_RUNTIME="no"` and check for
  startup `off` and an unloaded module. Restore the original setting and
  image afterwards. A missing setting on standard USB means off.
* **If supervision is not restored**, stop maintenance. Do not reboot after
  a failed write until the slot and recovery path are verified. Then boot
  the USB-WDT image again or set exactly one `WATCHDOG_RUNTIME="yes"` in
  `/etc/sysconfig/config` on writable storage and reboot a standard image.
  Confirm `armed=Y runtime=Y` and increasing pings in two `axe-status`
  samples 20 seconds apart. Do not manually arm an unattended watchdog.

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

## Firmware updater

Use `upgrade-fw` to install and verify a NAND image from Linux. You select
the target slot explicitly (`fw1` or `fw2`). The updater leaves the U-Boot
default unchanged. The legacy single-file invocation is no longer supported.

Use the NAND image from the release archive or `make release` and its
trusted SHA256 digest, not a USB test image.
The digest checks integrity, not the identity of the publisher.

Read-only checks (substitute a verified slot name for SLOT):

```sh
upgrade-fw show-boot-env
upgrade-fw image FILE SHA256
upgrade-fw plan SLOT FILE SHA256
upgrade-fw verify SLOT FILE SHA256
```

`image` checks the RAM copy, header, CRCs, gzip stream and SH32 marker.
`verify` compares that image and the final page padding with the selected
slot, skipping bad blocks. It rejects even corrected ECC in the pages read.
Build 100 requires USB recovery for updates and lacks `show-boot-env`.
Newer builds support normal NAND and standard USB boots. With streaming
stopped, `show-boot-env` reads SPI twice and
checks the environment CRC. Both `plan` and `write` repeat this check and
reject an unknown saved default. They require healthy writable
FLEX, no bad blocks in the target, DVB loaded but
stopped (`axe-satip stop`). Build 100 requires read-only data (`axe-data ro`).
Starting with build 101, stop users of `/mnt/data` but leave it writable.
After confirmation, the updater saves a recheck request, syncs and remounts
data read-only. It restores writable data only after successful verification.
If any prerequisite fails, it refuses to erase.

Starting with the build 102 updater (`d35e85e6`; not in USB #12 or NAND #14),
`show-boot-env` and `plan` also accept an active AXE runtime watchdog
without pausing it. Earlier updaters require a maintenance boot with
runtime supervision off. A normal write still requires it off.

On standard firmware only, a supervised operator may instead append
`--pause-watchdog` to the write command with an active AXE runtime
watchdog. First run `axe-nand test-watchdog` and require a successful
pause, resume and feeder check. The slot confirmation also authorizes
one continuous pause for erase, programming and readback. The updater
checks for a fresh ping before maintenance, verifies the pause before
erase and checks rearm and a new ping afterwards, including on I/O errors.
Last close requests rearm if the process dies. A hung operation has no
automatic reset. Never kill the feeder. If recovery is not confirmed,
keep power connected, inspect axe-status and do not reboot.

Only `upgrade-fw write SLOT FILE SHA256 [--pause-watchdog]` programs NAND. It requires a TTY
and a slot-specific confirmation. SLOT is fw1 or fw2. Prefer the other slot.
Overwriting the saved default requires typing `ERASE-DEFAULT-fw1` or
`ERASE-DEFAULT-fw2`. A manual U-Boot override can make the running NAND
slot differ from the saved default. Verify USB recovery and backups
first. The updater erases **all 256 blocks of the selected 32 MiB slot**
before programming the first page. It does not preserve the previous image
or switch slots. Readback compares with the verified RAM copy.
On failure keep power connected, stay in the running system and do not boot the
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
On builds with the updated report, compare `standby`, `standby_fault` and
`open_mask` across samples. These are frontend states, not proof of TS
delivery. If the driver failed to load, look for STV6120 and DVB probe
errors in the event history. SEC burst select/fifo/restore values are
transfer results, not DiSEqC payloads.

On RC14 and later with SCR/JESS, dropping the last client releases its PIDs but does not
immediately park the hardware. Adapter close follows the minisatip timeout
(default 30 seconds; zero disables automatic close). The shared input may
remain open while other adapters use it. Check standby after all clients
have disconnected and the timeout has elapsed.

### Optional DMA continuity counters (RC13 and later)

On the receiver, before starting a stream:

    echo Y > /sys/module/idl4k_nim/parameters/dma_cc
    cat /proc/axe_flow

Compare with a second sample during or after streaming. Disable with
`echo N > /sys/module/idl4k_nim/parameters/dma_cc` (default). No restart
is needed. The monitor observes packets before DVB delivery, without
changing their contents, delaying lock intentionally or polling I2C.

Each adapter reports `dma_cc` (1 when enabled), `cc_packets` (checked
packets for programmed PIDs except null packets), `cc_headers` (invalid
TS headers), and two disjoint counts of continuity jumps:
`cc_start_gaps` in the first four packets per PID and `cc_gaps` thereafter.
These count events, not missing packets. A jump need not reach the client.
History restarts on filter replacement, discarded batches and re-enabling.
Totals survive toggles, wrap at 32 bits and reset on LIVE initialization.
Zero gaps with no increase in `cc_packets` is not a successful test.

## Native build

Do not use the legacy flash scripts or assume module compatibility with Stage 116.

Use a Linux host with GNU make, GCC, binutils, flex, bison, bc, Perl,
Python 3, patch, tar, xz, sha256sum, curl and the OpenSSL/libelf development
headers. For a release also install G++, Git, CMake, autoconf, automake,
libtool, pkg-config, gettext, gawk, rpcgen, kmod (depmod and modinfo),
tic, gzip and bzip2. Use a checkout path without whitespace. The tested
host toolchain is [Bootlin SH4 musl 2025.08-1](https://toolchains.bootlin.com/downloads/releases/toolchains/sh-sh4/tarballs/sh-sh4--musl--stable-2025.08-1.tar.xz).
No Docker, STLinux installation, root privileges or previous build is required.

```sh
make -j4 dist
(cd out && sha256sum -c satip-axe-102-nand.fw.sha256)
python3 tools/check_image.py out/satip-axe-102-nand.fw
```

The build uses an existing `sh4-linux-gcc` and `sh4-linux-g++` on PATH
if available. Otherwise it downloads the Bootlin SDK above, checks its
SHA256 before extraction and installs it locally under `out/`. This
requires an x86-64 Linux host and the `file` utility. Run `make toolchain`
to prepare it separately. The archive is cached in `out/downloads/`.

Set the firmware build number in [VERSION](VERSION) only (e.g. `102` or
`102-rc1`). The numeric part is the stage; the complete version identifies
the archives, uImage headers and DVB module. Run `make test-archive` for
the matching host tests in `out/axe-102-tests.zip` (example for build 102).

`make dist` builds two public archives sequentially: `out/satip-axe-102-usb.zip`
for RAM boot and `out/satip-axe-102-nand.zip` for the manual updater.
It excludes personalized keys and RAM rehearsal flags. The NAND ZIP contains
the image, SHA256 checksums and five [U-Boot flash scripts](FLASH-RECOVERY.md#direct-u-boot-install).
Prefer `flash-inactive-fw1.scr` or `flash-inactive-fw2.scr` to protect the
current default. **`flash-fw1.scr` and `flash-fw2.scr` erase and rewrite
the selected slot on every USB boot**, even if it is already the default.
`flash-rotate.scr` writes the other slot and makes it the default.
**A second boot with the rotation stick overwrites the previous default.**
Only the script copied as `idl4k.scr` runs.
The Linux updater does not change the default slot. After build 100,
the NAND ZIP also includes `only-activate-fw1.scr` and `only-activate-fw2.scr`
to select an already installed image from that exact build without reflashing.
Use `make release` for NAND alone. It also leaves the uncompressed archive
contents in `out/`, including the gzip uImage with embedded initramfs.
These checks cover the image format, not operation on hardware. The build
never flashes a device. Use `make kernel` for the kernel and modules only,
or `make kernel-config` to stop after configuration.

The build downloads Linux 6.12.122, verifies the archive, applies the patches in
`kernel/series` and creates `out/build/.config`. To use a local archive,
set `LINUX_ARCHIVE` to its absolute path. Start with a fresh `out/`
directory after changing patches or after an interrupted extraction.

The kernel build automatically extracts the XP70 transport processor firmware
from the original `firmware/idl4k-1.25.0.157.bin` carried over from
`master`. No separate STAPI installation is needed. The extractor checks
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

## Remote diagnostics

For ongoing logging, configure a trusted LAN syslog receiver (UDP 514),
set `SYSLOGD_OPTS="-R 192.168.1.85:514"` with its address and reboot.
Check arrival with `logger -t axe test`. Local logread stays available.
UDP delivery is not guaranteed. Keep logs private.

For short tests, run `sh debug/axe-klog.sh 192.168.1.13` on a host with
working key-based SSH and a verified host key. Each connection replays
the available kernel ring with sequence numbers and microsecond timestamps,
then streams new records or a heartbeat every five quiet seconds. Logs
grow in the host working directory until Ctrl+C; monitor disk space.
Neither method guarantees the final messages of a lockup.

### Watchdogs

The supplied USB script sets `axe.bootwdt=1` for Linux startup. This
overrides the boot watchdog setting, not the runtime watchdog. An
`axe-status` line of `boot WDT: stopped ok` is expected after a normal boot.
New CFGVER 21 installations enable both WATCHDOG_BOOT and WATCHDOG_RUNTIME.
On a standard image, a missing `WATCHDOG_RUNTIME` setting means off, including
on legacy CFGVER 15. To opt in, set exactly one `WATCHDOG_RUNTIME="yes"`
in `/etc/sysconfig/config`, not the RAM copy `/etc/axe-active.config`.
After reboot check for `armed=Y runtime=Y` and increasing pings in two
`axe-status` samples at least 20 seconds apart. A failed or skipped
startup is not the same as a deliberately disabled watchdog.

For supervised USB tests only, `make usb USB_WDT=1` creates a separate
`satip-axe-102-usb-wdt.zip`. Use the USB instructions below with this
archive and its matching filenames. On a successful configured boot it
overrides WATCHDOG_RUNTIME even if set to no. Check `axe-status` for
increasing pings. A stalled feeder may reset the box after about 86 s;
loss of network alone need not trigger it. Do not use for firmware updates.
See [Manual NAND refresh](#manual-nand-refresh) for the repair-only pause.
Boot the normal USB image to return to the configured policy.

### Netconsole (optional)

For the RC5 watchdog test on 192.168.1.13, run
`sh debug/axe-netconsole-run.sh` from the test host on the same /24.
It requires key-based SSH, Python 3, curl, /tmp/axe-ts-check and free
UDP port 6666. It starts the receiver, checks delivery, captures ARD
for 20 seconds and unloads netconsole. Evidence stays in /tmp on the
host. Pass a foreground command as arguments to replace the capture.
The manual alternative follows.

Use only on a trusted LAN: UDP logs are unencrypted and may contain
private information. Start the receiver on the same subnet first,
allow UDP 6666 from the box and monitor free disk space:

    python3 debug/axe-netconsole.py 192.168.1.85 192.168.1.13

On the box, substitute the actual addresses. Resolve the receiver's
Ethernet address first to avoid broadcasting kernel messages:

    ping -c 1 192.168.1.85
    mac=$(awk '$1=="192.168.1.85" && $3=="0x2" && $6=="eth0" {print $4; exit}' /proc/net/arp)
    test -n "$mac" && modprobe netconsole netconsole="+6665@192.168.1.13/eth0,6666@192.168.1.85/$mac"
    echo '<3>AXE netconsole test' > /dev/kmsg

Confirm the test in the receiver before starting a workload. The plus
sign requests kernel sequence numbers and timestamps. The module needs
no userspace forwarder after loading, but a stalled CPU, NIC or lost
packet can still hide a crash. Unload with `rmmod netconsole` or reboot.
Stop the receiver with Ctrl+C. This does not change remote syslog.

## USB RAM test (no serial console required)

For best compatibility with the original IDL4K U-Boot, use a small USB 2.0
stick with an MBR partition table and one FAT32 partition. In our experience,
1–8 GB is a good starting point, not a hard limit. U-Boot may miss USB 3.x
sticks and larger USB 2.0 sticks even when Linux mounts them normally.
Making the partition smaller may not help. This also applies to USB flashing.

Run `make usb`. Extract `out/satip-axe-102-usb.zip` at the root of
the first partition of a separate empty FAT32 stick. Keep the filenames
`satip-axe-102-usb.fw`, `idl4k.scr` and `SHA256SUMS` unchanged.
Verify with `sha256sum -c SHA256SUMS` from the stick. Do not add the NAND image.
On IDL4K units configured to run updatefw before booting NAND, cold boot
with the stick in USB0. The script loads the test kernel into RAM, without
saving the U-Boot environment or programming either NAND firmware slot.

For an offline network diagnosis use `make usb USB_DIAG=1` instead and
extract only the matching `*-usb-diag.zip` as above. This variant writes
a new `AXE-BOOT-XXXXXX` file (random suffix) on USB0 when it finds both
the matching firmware filename and `idl4k.scr` on writable FAT32.
Allow at least 90 seconds before shutdown. The log contains boot phases,
PHY, link and packet counters, DHCP, IPv4 presence and service status,
not the full kernel log or configuration. A missing file is inconclusive:
the kernel must reach init and mount the stick. Standard images do not
include the logger.

Verify the running image, not just the presence of a mounted stick:

```sh
cat /etc/axe-usb-test
cat /sys/module/idl4k_nim/version
axe-status
```

For build 102 expect `102` and `102-21504`. A warm reboot can
miss USB and start NAND instead. If the marker is missing, stop; do
not start maintenance. After a clean shutdown, retry a cold USB boot.

USB boots use the existing NAND settings and SSH keys. As on NAND boots,
the data filesystem mounts read/write after successful FLEX and BBT checks.
Changes under /mnt/data persist across reboots. Both boot paths expose all
five MTD partitions writable after validation, as in the legacy firmware.
Only data is mounted. No firmware slot is flashed automatically. Check
axe-data status for data_rw=Y, all_rw=Y and a writable mount. Use axe-data
ro for backups; this remount does not write-protect raw MTD devices.
Networking defaults to DHCP, MTU 1500 and a transmit queue length of 2000.
Boot requests scatter-gather and GRO on, GSO off, and applies the network
sysctls in /init without requiring custom hooks.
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

## First boot

On writable, checked JFFS2, both USB and NAND boots create missing
`/mnt/data/satip-axe/sysconfig` directories and install `/etc/config.default`
as `config` if absent, even alongside unrelated data. Existing files,
including invalid or empty configurations, are never reset. The firmware
does not format a missing or unreadable filesystem. Defaults follow build
27: DHCP, satip-axe, Direct minisatip, 16 dB, cron with root crontab import
and OSCam only with its own configuration. Configure SCR before streaming
on a shared cable. Telnet, FTP and SSH password login remain disabled.

For a receiver without SSH access, build a **private** setup stick:

    make USB_WDT=1 AXE_FIRST_KEY=/absolute/path/to/key.pub usb

Use the resulting `-personal.zip` as described above. Supply one OpenSSH
Ed25519 or RSA public key (requires ssh-keygen on the build host).
Only when creating a missing config will this install a missing
`authorized_keys`. Never distribute personalized images. Without a key
use the serial console to install a root-owned mode 0600 authorized_keys
and reboot. With SSH enabled, each missing Ed25519 and RSA host key is
generated locally and saved in sysconfig with mode 0600. Existing keys
are not replaced. ECDSA keys are loaded if present. Verify fingerprints locally.

For a **disposable rehearsal**, add `USB_FIRSTBOOT=1` to that command.
The `-firstboot-personal.zip` image uses tmpfs instead of probing NAND.
Expect DHCP, `RAM 20` in /tmp/axe-config-source, and a different SSH host
key on every boot. Use a separate known_hosts file. This does not test
JFFS2 persistence. Check the real USB boot marker before assuming isolation.

### Local time

The receiver displays UTC by default. Chrony synchronizes the clock but
does not select a time zone. To use German local time, including daylight
saving time, run these commands on a Linux host with `tzdata` installed.
Replace `192.0.2.1` with the receiver's address:

    scp /usr/share/zoneinfo/Europe/Berlin root@192.0.2.1:/etc/sysconfig/localtime
    ssh root@192.0.2.1 'cp /etc/sysconfig/localtime /etc/localtime && date && date -u'

The second command applies the change immediately and shows local time
followed by UTC. For another region, choose its file under `/usr/share/zoneinfo`.
At boot the receiver copies `/etc/sysconfig/localtime` to `/etc/localtime`
only if it is a regular file, not a symlink. The setting persists on
writable NAND but is lost on reboot in the disposable RAM test.

## Upgrading from Linux 2.6

Before trying USB boot, check access on the **old** firmware. The new
Dropbear accepts keys only. A successful password login or a key installed
only in RAM is not enough. In `/etc/sysconfig`, verify:

- `authorized_keys` contains your public key. Use a root-owned regular file
  with mode 0600 or 0644, not a symlink.
- Preserve any valid `dropbear_{ed25519,ecdsa,rsa}_host_key` as a
  root-owned regular file with mode 0600. Do not share the private key.
- Use `DROPBEAR="yes"`. No password, Telnet or FTP fallback is provided.
  Without readable NAND keys, ordinary USB media cannot restore SSH access.

Build 100 accepts CFGVER 15 and 20. Build 101 also reads
CFGVER 1 through 14 and early unversioned perexg templates with an explicit
IPV4 setting and a recognizable service switch. These boot without rewriting
the original configuration. A missing pre-CFGVER 8 hostname defaults to
`satip-axe`. Older templates may enable wildcard USB exports by default;
these are suppressed for pre-15 profiles. Use a specific host or subnet.
The optional migration tools still target CFGVER 15, not older profiles.
The loader reads literal settings, not shell commands. On invalid network
configuration it tries DHCP; check the lease if the static address is absent.
The version 21 template is installed only if the file is absent.
It sets `AXE_RT="yes"`. A missing entry also enables on-demand offload,
including on CFGVER 15 and 20. Set `AXE_RT="no"` to disable autostart.
Use `axe-rt start|stop|restart|status` for manual control. NAND repair and
flash commands pause a running supervisor and restore it unless a reboot
is required or the write state is uncertain. Read-only checks do not pause
the supervisor. The image reserves 4 MiB at boot even if
autostart is disabled. The service never arms, feeds or disarms a watchdog.

For pre-15 profiles, the first switch set to `"yes"` wins in historical
order: `MINISATIP`, `MINISATIP5`, `MINISATIP7`, `MINISATIP8`. Only its
matching `_OPTS` is read. No legacy executable is loaded. Builds 15 and 16
both shipped CFGVER 14, but with different default programs.

- Classic minisatip used `-d` for a numeric device ID and `-X` for the
  SCR input. The patched minisatip5 used `-D` and `-U`, respectively.
  Do not treat DiSEqC commands or XML paths as device or input numbers.
- For minisatip7/8, the documented `-9` input is zero-based. The launcher
  accepts a single shared input or repeated identical inputs. For minisatip8
  a complete shared map such as `--dmx-source 0-3:1` selects input B.
  Use `--scr-input 2` in new configurations. Keep all four user bands.
- Numeric packet skipping (`-M` on classic/5/7) is obsolete. Variant 8
  uses `-M` for signal scaling. Split SCR groups, linked tuners, forced
  band selection and unsupported power policies require manual review.

Run `axe-satip check` to validate the selected options. An unsupported
option prevents minisatip startup without disabling networking or SSH.

**Review custom startup tasks before enabling them.** Both USB and NAND
boots use the same persistent settings. Missing hook switches remain off on
all profiles. Hooks and cron import require CFGVER 15, 20 or 21. They take effect after reboot, not during
watchdog recovery. Never enable old scripts that load 2.6 drivers.

- Set `CROND="yes"` and `CRON_IMPORT="yes"` to copy
  `/etc/sysconfig/crontabs/root` into RAM at startup. Use standard
  five-field schedules, not `@reboot`. Edit the NAND file for permanent
  changes; `crontab -e` edits only the RAM copy. Without import, crond
  starts with an empty list. Newly generated configs enable both switches:
  a trusted root crontab will run even if it predates the new config.
  A missing crontab starts an empty schedule.
- Set `BOOT_HOOKS="yes"` to allow the following root shell scripts:
  `EARLY_CUSTOMD="/etc/sysconfig/early-customd"` before networking (and,
  since 101, before DVB and optional modules). Use the late hook for
  module dependencies: `CUSTOMD="/etc/sysconfig/customd"` after network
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
- The STx7108 idle workaround is built into the kernel. Linux 6.12.122
  replaces the old board-specific stmmac RX changes with its upstream RX
  path. Verify Ethernet throughput and errors on hardware.
- minisatip 2.0.227 uses Linux DVB, SRT (without encryption) and libdvbcsa.
  libdvbcsa is its own package (packages/libdvbcsa.sh), shared with the
  VDR dvbapi plugin. It builds 1.2.0 plus the unreleased upstream merge
  request 18 series (basis of 1.3.0) with -fno-tree-vectorize, about 76 %
  more packets per second than 1.2.0 on the box. Replace the patch with
  1.3.0 once released. Verify CPU load and descrambling on hardware.
  Recheck quad reception and retunes before using it for recordings.
  The batch client uses the local AXE RT ioctl when available. Standard
  USB and NAND images start a supervisor; the core starts on demand.
  They process batches on the host if the interface is absent or busy.
  `make rt-minisatip` also builds a separate client and comparison tool
  in `out/rt-minisatip/` for the lab image.
  The DVB module defaults to sparse PID bitmap clearing and rotating
  the first channel drained per pass. For comparisons between runs,
  `sparse_pid` and `rotate_drain` in `/sys/module/idl4k_nim/parameters/`
  can each be set to `N` without changing tuner assignments.
  The legacy setting `STV6210_BAMP="16dB"` controls STV6120 baseband gain
  on all four paths at module load. Use 0 to 16 dB in 2 dB steps. As in
  build 25, odd values round down and an omitted setting defaults to 16 dB.
  Check `/sys/module/idl4k_nim/parameters/bamp_db` for the selected value.
  Without `-u`, `-j` or `-Q` in `MINISATIP_OPTS`, the launcher assumes four
  independent universal LNB feeds. Experimental `-Q` / `--quattro` fixes
  inputs 1..4 to HH, VH, HL, VL respectively (18/13/18/13 V, tone on
  inputs 1 and 2). RC17 powers all four from the first frontend open
  until the last close by default. Direct turns off each feed separately.
  Both modes park unused PLLs and demod clocks, then enter full standby
  on last close. Allow for the adapter timeout. Check `standby` and
  `open_mask`; `parked_mask` tracks individual paths outside full standby.
  In Quattro, `/proc/axe_sec` shows HH/VH/HL/VL as hexadecimal masks
  of routed frontends (bit 0 = FE1, e.g. HL=c means FE3 and FE4).
  These reflect tune requests, not HTTP client counts or lock success.
  Experimental `QUATTRO_PLANE_PM="yes"` in the active configuration
  powers only requested planes on tune, including shared routes. Use
  only if the installation supports independent feed power. Leave unset
  or set to "no" otherwise. Restart axe-satip to apply.
  The launcher consumes this option; the driver routes each tuner to the
  requested plane. Only one satellite position is supported in this mode.
  With all four inputs enabled, SAT>IP `fe=1..4` maps to adapters 0..3.
  With only C and D enabled (`-e 2,3`), use `fe=1` for C and `fe=2` for D.
  The adapter numbers in `-A` and `/proc/axe_tune` remain 2 and 3.
  Check `axe-satip check` and
  `cat /proc/axe_sec`: direct mode reports four requested voltages and a
  high-band mask (bit 0 = adapter 0). These are not electrical measurements.
  For separate universal LNB feeds on different satellites (experimental,
  host-tested only), use e.g. `MINISATIP_OPTS="-e 0-2 -A 0:0:0,0:1:0,1:2:0"`.
  This connects Astra to inputs 1 and 2, Hotbird to input 3 and leaves
  input 4 unused. Request `src=1` for Astra or `src=2` for Hotbird and
  omit `fe=` for automatic tuner selection. Example VDR sources.conf:
  `S19.2E 1 Astra` and `S13E 2 Hotbird` on separate lines.
  Each `-A` entry is zero-based source:adapter:local-position. Map each
  enabled adapter exactly once; only local position 0 is supported here.
  This is not a physical DiSEqC switch. Do not combine these options with
  `-Q`, `-u` or `-j`.
  Single-cable installations must explicitly configure quad EN50494 (`-u`)
  or JESS (`-j`); there is no implicit 1210/1420/1680/2040 MHz fallback.
  The shared cable defaults to LNB1. To use LNB2, LNB3 or LNB4, add
  `--scr-input 2`, `--scr-input 3` or `--scr-input 4` to `MINISATIP_OPTS`.
  This launcher option selects the physical input for all four receivers,
  LNB power and SCR/JESS commands. Do not renumber the user bands.
  Alternatively use one complete zero-based minisatip mapping:
  `-S 1-3:0`, `-S 0:1,2-3:1`, `-S 0-1:2,3:2` or `-S 0-2:3`, respectively
  for LNB1 through LNB4. Mixed masters are not supported. Check the
  generated mapping with `axe-satip check` and the selected connector
  with `cat /proc/axe_sec` (`input=1..4`). Alternate inputs are experimental
  and have not yet been verified on hardware.
  JESS entries use
  adapter:slot-MHz with an optional -PIN (1..255). As with upstream
  minisatip, the PIN is visible in process arguments and may appear in
  verbose logs. Omit it for unprotected user bands.
  On a USB test boot with idle LIVE, axe-satip jess-test restarts minisatip
  with the explicitly configured user bands in JESS mode for this run only.
  Use axe-satip live to return to the stored configuration. With MINISATIP="yes", autostart and
  restart enable the live transport path as well as the daemon.
- Native DVB (experimental, RC11): with `MINISATIP="no"`, configure the
  physical wiring in `MINISATIP_OPTS` as above. Run `axe-satip board`
  manually before starting a native tuner application. This enables SEC
  and LIVE, not the daemon or playlist. The application must tune the
  frontend itself. SCR/JESS accepts commands through one master or each
  frontend without changing modes. The legacy `axe-satip board per-fe`
  spelling still works. Assign each FE its configured slot and
  frequency. All bursts still use the same physical input. Serialize the
  18 V / command / 13 V sequence across clients: a competing request can
  return EBUSY. Always restore 13 V or close the writer after a command.
  The slot selects the receiver, not the sender. Dynamic UB pools are unsupported.
  Only DVB-S/S2 are advertised. DTV_CLEAR defaults to automatic inversion;
  explicit inversion and DVB-S2 Gold indices 0..262142 need RF validation.
  Use individual PIDs (64 feed slots per adapter, no wildcard 0x2000).
  Close all feeds and frontend writers before `axe-satip stop`. Check
  `axe-satip status` for `mini: board`. This is not a VDR compatibility claim.
- OSCam is opt-in. Supply your own `/etc/sysconfig/oscam/oscam.conf`,
  set `OSCAMD="yes"` and include the matching DVBAPI endpoint in
  MINISATIP_OPTS (e.g. `-o 127.0.0.1:9000`). No default password is installed.
- Set `NFS_SHARE="server:/export"` for the optional NFSv3 mount at
  `/mnt/mnt`. The client waits for Ethernet link and IPv4, then mounts
  over TCP with locking and `exec,nosuid,nodev`. Use a trusted export:
  compatible SH4 programs can run directly from it. Without this setting
  the client mount is disabled.
- Chrony is the boot clock service. The existing `NTPD_OPTS="-p HOST"`
  selects one IPv4 time source. Missing or disabled settings stay off.
  The generated /etc/chrony.conf does not import legacy daemon directives.
  Drift is saved under /etc/sysconfig/chrony on trusted writable NAND.
  Check `chronyc tracking` and `axe-status`; do not start ntpd in parallel.
