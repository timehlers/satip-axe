# IDL4K Linux 6.12 release gates

Build 100-rc3 is a USB test, not a flash recommendation. Recheck all hardware
gates on the final image, including a cold boot and restart without TTL.

## RC 100 review of a966c66b

Source and host checks only. The existing staging directory is not an RC.

- [x] Shutdown and bundled writer wrappers share the maintenance lock.
  Host shell checks: sh debug/test-nand-lock.sh. Verify axe-power daemon
  inheritance through the delayed reset on SH4. Raw MTD access bypasses it.
- [ ] FLEX now serializes MTD reads with data refresh. Verify concurrent
  reads, busy mounts, RO enforcement and recovery after partial writes.
  The reboot path still needs a successful unmount. Confirm backup and
  recovery before testing; never use a production unit as a fault fixture.
- [x] Host simulation of axe-nand repair data: prompt, watchdog, device
  identity, RW and already-RO mounts, failed or ineffective remount, reboot
  flag, uncorrectable data, erase failure, readback mismatch and final status.
  The FLEX callback is simulated. Firmware refresh has function-level tests
  only; neither replaces hardware validation.
- [x] Report disabled, waiting and stale states. No NTPD_OPTS means no
  automatic scan, including with the stock CFGVER 20 template. Recheck on
  hardware without network time, after reboot and after maintenance.
- [ ] Verify the actual playlist URL from desc.xml on a migrated receiver.
  Check local /playlist with and without /etc/sysconfig/playlist, port 80
  after stop/restart and external -p passthrough. No /media listing.
- [x] Host checks: test-gain, test-report, test-satip-modes, test-nand-health
  and simulated NAND refresh with UBSan passed. Migration previews for both
  supplied templates were idempotent and preserved network settings. This
  does not test arbitrary user configuration, installation or rollback.
- [x] Compared configs/rootfs.list with out/clean/out/userspace: 344 BusyBox
  link entries, no missing explicit applets or userspace files, 24 web
  assets. Recheck the new image, including executable versions on SH4.

## Evidence from .3

- [x] 100-rc1 USB quad SCR (axe100-scr.h61RKo): 540 s, 23 FE4 retunes,
  27 captures, PASS without warnings. Same image minisatip process throughout,
  no CC gaps or SEC send errors. CPU busy 46.25% (XP70 worker 5.71%,
  minisatip 39.22%), TX 2784.2 MiB. All five bandwidth samples reported
  zero buffered and dropped. This is not a wall power measurement.

- [x] 100-rc1 USB boot: NAND 20, four frontends, minisatip from /sbin,
  runtime watchdog, USB and JFFS2 RW. Health record at 07:30:04 UTC:
  FW1 CRITICAL (377 corrected, 1 failed), FW2 OK (0/0), data WARNING
  (14 corrected, 0 failed). FW1 header OK, payload CRC BAD on both scans;
  failed payload page NAND 0x01390800 (slot offset 0x00f70800). Repeat:
  FW1 corrected in 145 vs 146 blocks; data 13 corrected in two blocks.
  Micron 2cf1809502, ONFI 10, required 4/512, active 1/256.

- [x] Stage 117 USB boot: CFGVER 20, SSH, DHCP/static network as configured,
  runtime watchdog, USB RW and four frontends. NAND data was RO in that test.
- [x] Stage 117 plus RAM NIM 117-pid64: 256 adds/removes, PAT and last-slot
  video on each adapter. Four concurrent streams, 11 retunes, 15 captures,
  270 s, no test warnings or PID exhaustion in the supplied log.

- [x] Stage 119 USB direct1: NAND 20 settings without -u survived sync and
  reboot. FE1 on LNB1, Astra 19.2 E: six 20 s captures (ARD, ZDF, 3sat,
  SPORT1, RTL, ARD). All four levels, expected IF and TSID, 692950 packets,
  no CC, sync, header or SEC errors. ARD to ZDF kept sent=4.

- [x] Stage 119 USB direct1: FE2 on LNB2 passed the same six captures
  across all four Astra levels. Expected IF and TSID, commanded=lock=2,
  high=2 only in high band. ARD to ZDF kept sent=14. No CC, sync, header
  or SEC errors in 768137 complete packets; 3sat ended with 64 extra bytes.

- [x] Stage 119 USB direct1: FE3 on LNB3 passed all six captures across
  all four Astra levels. Expected IF and TSID, commanded=lock=4, high=4
  only in high band. ARD to ZDF kept sent=24. Across 772860 packets,
  no CC, sync, header or SEC errors and no trailing bytes.

- [x] Stage 119 USB direct1: FE4 on LNB4 passed all six captures across
  all four Astra levels. Expected IF and TSID, commanded=lock=8, high=8
  only in high band. ARD to ZDF kept sent=34. Across 772861 packets,
  no CC, sync, header or SEC errors and no trailing bytes.

- [x] Stage 119 USB direct1 negative control: only LNB4 connected, FE3
  selected. All six 20 s requests returned zero bytes, each snapshot
  showed lock=0 and sec_send_errors stayed at zero. The positive reception
  script reported FAIL as expected. No concurrent FE4 stream was tested.

- [x] Stage 119 USB direct1 (cpu10 path without DMA CC probes) + verified
  mini119c RAM override: quad SCR on 1210/1420/1680/2040 MHz, 540 s,
  23 FE4 retunes, 27 captures (VSSKTo). PASS without warnings, zero SEC
  send errors, CPU busy 51.11%, TX 3013.1 MiB. Standard launcher restored.

## Evidence from .13

- [x] 100-rc1 manual NFSv3 TCP mount, DVB stopped, runtime watchdog off,
  JFFS2 remounted RO. All five ECC-processed partition dumps had expected
  sizes; two FW2 reads compared identical. File TAR listed successfully;
  SHA256SUMS verified. FW1 is damaged evidence. No OOB, reserved BBT or
  SPI in these dumps. Recovery and restore not yet validated.
  Post-backup FW2: both CRCs OK, 99 corrections in 64 blocks, no failures.
- [x] .13 RC1: interactive FW2 preflight reached the confirmation prompt
  after verifying 64 blocks (8 MiB). Answered NO; data stayed RO and
  erases/markers/errors stayed 0/0/0. No write or recovery test. The full
  slot dump is not a standalone NAND image accepted by upgrade-fw.
- [x] .13 RC1: repeat FW2 preflight refused block 7 before erase.
  Read-only comparison found intermittent corrections at block/page
  10/62, 96/12 and 7/29; no data or OOB mismatch. Full slot matched backup.
- [x] .13 USB a273b31d: three identical FW2 reads, 99 corrections across
  64 blocks. Confirmed refresh: FLEX erases=64 markers=0 errors=0.
  Final verification and separate check: both CRCs OK, 0 corrected/failed.
- [x] .13: cmp confirmed all 32 MiB of refreshed FW2 matched the external
  pre-refresh backup. NAND bootability has not been tested.
- [x] .13 USB: stopped SAT>IP, remounted data RO, axe-nand verify data
  returned three identical reads, blocks 73 and 267, FLEX counters 0/0/0.
- [x] .13 USB: fresh external dump matched, TAR listed. Data refresh of
  blocks 73 and 267 raised FLEX erases from 64 to 66, markers from 0 to 2,
  errors 0. Three identical RO reads without corrections or failures;
  cmp matched the entire pre-refresh data dump.
- [x] .13 USB reboot: automatic and manual scans both reported FW2 and
  data OK (0 corrected, 0 failed), data mounted RW. The same four JFFS2
  CRC notices persisted. FW1 remains CRITICAL (one uncorrectable error,
  bad payload CRC). This did not test a NAND boot.

- [x] 100-rc1 initial SCR (axe100-13.cIfnxP): slots 0-3 at
  975/1025/1075/1125 MHz, 540 s, 23 retunes, 27 captures, clean PASS.
  CPU 44.22%, XP70 worker 5.30%, minisatip 37.72%, TX 2562.8 MiB.
  Two B0 completions, no SEC send errors.
- [ ] 100-rc1 JESS UB1-4 (zYLh70): 540 s, 23 retunes, 27 captures.
  FAIL: ARD video/audio each had one CC gap (packets 23012/23018;
  video in sample 6). No other gaps in manual check. CPU 45.00%,
  no SEC send errors. Repeat FUUZBn (same duration and load): FAIL, one
  ZDF video CC gap (PID 17de, packet 34233, sample 6), no other gaps
  across 27 captures, CPU 44.63%, no SEC send errors. Sample times are
  per capture: ZDF starts 2 s after ARD. Neither run showed later gaps;
  investigate staggered startup separately. Keep the 5 s limit unchanged.
- [x] 100-rc1 Fuba DEK 584 SCR UB5-8 (2HhuqS): 1175/1225/1275/1325 MHz,
  slots 4-7 on adapters 0-3. PASS: 110 s, 3 retunes, 7 captures, expected
  TSIDs, no gaps or SEC send errors. CPU 43.12%. Launcher restored SCR
  UB1-4 (PID 959); no further capture on those slots in this test.

- [x] 100-rc1 USB: CFGVER 15, SCR 975/1025/1075/1125, four frontends,
  runtime watchdog off. Userspace checks passed including both HTTP pages,
  OpenSSL and 0 dB gain. oscamd running; no ttyUSB devices to test aliases.
- [x] Both RC1 receivers report Micron 2cf1809502, ONFI 10, required 4/512,
  active 1/256, BBT pages 65472/65408 v1 and no reported bad blocks.
  .13 scan corrected/failed: FW1 111/1 CRITICAL, FW2 99/0 WARNING,
  data 3/0 WARNING. FW1 header OK, payload BAD on both scans; repeat
  110/1, failed payload page NAND 0x009c8800 (slot offset 0x005a8800).
  FW2 header and payload OK with corrections across 64 blocks.
- [ ] .13: investigate JFFS2 data CRC failures at 0x0217f6f0 and 0x0225cfb8
  separately from known inode CRC failures at 0x009397ec and 0x0093b7ec.
  Current inode candidates: m3u.txt (6 v24), satellites/5.tlist (15 v2),
  services.json (3 v85, both inode failures). All four following pages
  read as FF. Both data CRCs reproduced: m3u.txt offset 16384, 709/913
  compressed bytes beyond the boundary; 5.tlist offset 0, 15/19 bytes
  beyond it. Current paths do not establish which versions are in use.
  Verify external backups before maintenance.
  Host helper: `python3 debug/axe-backup-100.py RECEIVER` with RC1 USB,
  idle tuners, no bad blocks and data already mounted RO. Private output
  under HOME: two ECC-processed reads per partition and a file archive.
  No SPI, OOB or reserved BBT. PARTIAL/UNVERIFIED is evidence only, not a
  recovery image. SHA256SUMS checks local bytes, not recoverability.

- [x] Stage 119 USB boot: CFGVER 15, SSH, static IP, USB and NAND data RW,
  all_rw=Y, four frontends. Runtime watchdog off.
- [x] EN50494 and EN50607 without PIN on slots 0-3 at 975/1025/1075/1125 MHz.
  RAM sec5: 270 s JESS repeat passed with 11 retunes after an earlier ARD
  startup CC warning. Subsequent SCR tests used a fresh boot.
- [x] RAM cpu10 + mini119b, SCR: 540 s, 23 retunes, 27 captures, four B0
  completions and no SEC errors. ZDF audio/video CC warnings at second 3;
  no later gaps reported. CPU busy 52.99%, TX 2925.8 MiB.
- [x] SCR with mini119c and RAM gap1 (cpu10 with DMA audio/video CC probes):
  three 540 s runs, 69 retunes, 81 captures, 53,499,723 DMA packets.
  No CC errors on monitored PIDs or in captures, no ring overflows or SEC
  errors. One partial final packet (28 bytes at curl timeout). CPU busy
  50.33%, 50.08%, 50.76%. The probes are not part of the production build.

## Userspace compatibility

Compared the rootfs inputs of Jalle build 25 (a9397ccf) and legacy-2.6
(0acb57da) with the unpacked axe119-report1-tcp-usb.zip initramfs.
Presence below does not establish runtime or command-line compatibility.

- [x] compat1: compared BusyBox configuration with 1.26.2; verified all
  344 generated applet names in the image. Restored ash history (255 entries,
  1024-byte lines, SAVEHISTORY and HISTFILESIZE; SAVE_ON_EXIT off), RANDOM,
  ash help and thread display. Not a 1:1 port: retain AXE init, power and
  watchdog handling, key-only SSH and no Telnet or FTP server.
- [ ] Verify /root/.ash_history across successive SSH sessions and confirm
  reboot clears it. Recheck module loading, mounts, network and shell scripts.
- [x] Packaged: chronyd, chronyc, ethtool, nano, addr2line, iperf3, oscamd,
  nandwrite2, senddsq, sftp-server and minisatip. Dropbear multi-call
  links: dropbear, dbclient, dropbearkey, dropbearconvert and scp.
- [x] compat1: verified /sbin/{dropbear,senddsq,minisatip}, /usr/bin/{scp,
  dropbearkey,openssl} and all 24 minisatip web assets in the USB image.
- [x] Port build 25 axe-settings and i2c_mangle gain mapping to STV6120
  registers 0x01/0x0b. Host tests: `sh debug/test-gain.sh` and
  `sh debug/test-report.sh`. Previous stage 119 reception tests used
  fixed 16 dB even when the configuration requested 0 dB.
- [x] .3 100-rc1: userspace executables present, OpenSSL 3.5.10 runs,
  ash history present, 0 dB gain. Both status.html and satfinder.html
  passed installation and HTTP checks via eth0.
- [x] .13 RC1: userspace checks including HTTP and 0 dB gain passed.
  Concurrent SCR passed (540 s, 23 retunes). Both JESS runs reported
  continuity gaps at 6 s; neither is a clean pass.
- [ ] .13: verify warm module reload at 0 dB.
- [ ] Test launcher restart, RAM overrides and legacy custom scripts on SH4.
- [x] Source comparison: axe-report provides snapshots, not the legacy
  axe-debug reset, STAPI/PTI controls or axehelper wait, I2C decoder, scan
  and register access. Do not port raw bus writes into the support tool.
  Keep proprietary main_axe.out and its driver stack out of the DVB path.
- [x] Source comparison: axe-hotplug dispatches block and tty events to
  axe-media and axe-tty instead of sd-hotplug.sh and tty-hotplug.sh.
  Configured serial aliases must start with ttyUSB. Test attach/remove on
  hardware below. Boot uses BusyBox ntpd via axe-time, not chronyd.

## Hardware coverage gaps (non-blocking)

- Switching between satellite positions: external testing needed for
  committed/uncommitted DiSEqC and mini-burst. Record the switch model,
  port mapping, expected satellite and `axe-report --watch` output.
- Physical Quattro LNB: the fixed-output multiswitch test verifies routing,
  not electrical operation with a Quattro LNB.

## Still required

- [x] Compare wall power (W) on Linux 2.6 with original AXE drivers vs
  Linux 6.12 with our drivers. Use the same receiver, PSU, LNB setup,
  peripherals and channels. Average over equal intervals after settling;
  use one distinct transponder per active tuner. On the LAN host run
  `python3 debug/axe-power-test.py RECEIVER` with an external wattmeter.
  Stop other clients and confirm idle first. Each step settles for 30 s,
  then measures TS throughput for 60 s. Enter average watts at the prompt.

  | Load | 2.6 original (W) | 6.12 (W) | Delta (6.12 - 2.6, W) |
  | --- | --- | --- | --- |
  | Idle (no streams) | 9.5 | 14.9 | +5.4 |
  | 1 stream | 14.3 | 17.3 | +3.0 |
  | 2 streams | 15.5 | 18.2 | +2.7 |
  | 4 streams | 19.4 | 19.7 | +0.3 |

  .3 USB measurements: Jalle original (0, 9.84, 23.01, 47.14 Mbit/s)
  vs 100-rc1 (0, 12.97, 25.23, 39.42 Mbit/s) after the isolation test.
  Initial RC1 and Stage 116 idle readings were 14.6 W.
  Separate RC1 isolation run: SAT>IP stopped 14.9 W, DVB unloaded
  14.9 W, both STV0900 in standby 13.4 W, registers restored 14.9 W.
  The 1.5 W reduction is diagnostic only, not a production idle result.
- [ ] Check tuner power and remaining board draw before release. Verify
  standby and wake under shared-chip operation and after the last stream.

- [ ] Verify on-device NAND health after NTP sync with CROND off, including
  syslog warnings, persistence across reboot and no scan on a read-only
  mount. Coordinate the flash updater with /var/run/axe-nand.lock.
  Host fixtures: `sh debug/test-nand-health.sh`.
- [ ] Validate manual NAND refresh on expendable hardware with backup:
  firmware CRCs, data RO remount (no unmount), cleanmarker preservation,
  refusal on uncorrectable errors, reboot and compare files and ECC.
  Host simulation: gcc -O2 -fsanitize=undefined -fno-sanitize-recover=all debug/test-nand-repair.c -o out/test-nand-repair
  then run out/test-nand-repair.

- [ ] .13: verify OSCam functionality and USB serial aliases with hardware.
- [x] Compare `axe-report | grep -E 'nand_info=|^mtd[0-9]'` on .3 and .13
  after USB boot. ONFI 0 means no parsed ONFI data; required 0/0 means
  unknown. ECC pairs are correctable bits / bytes. Counters reflect reads
  since registration, not a full scan or a count of unique damaged cells.

  Keep the boot format unchanged. ID 2cf1809502 is required for RW and
  suggests optional Micron on-die ECC. Legacy a9397ccf nand_base.c excludes
  IDL4K from automatic activation. Linux 6.12 nand_micron.c tests by toggling
  the feature; FLEX does not allow this. U-Boot rev47 booted our Hamming
  FW2 (1/256, OOB 40..63); stronger format support is unverified.
  Micron 4/512 uses OOB 8..15 in each 16-byte section, conflicting with
  the existing JFFS2 marker at 2..9. For a future data-only migration,
  evaluate software BCH on a disposable image with separate ECC handling
  (one shared chip today), preserving boot partitions, BBT and bad-block
  markers. Require backup, restore and rollback tests before hardware use.
- [ ] Repeat SCR -> JESS -> SCR without reboot on the release candidate.
  Verify lock, transport IDs, CC, PID continuity and concurrent recordings.
  Investigate any midstream loss (earlier Stage 119 SCR ZDF gap at 128 s).
  Check JESS PIN and high user bands on hardware. 13 V-only mode is not implemented.
- [ ] Recheck midstream losses on .13 without DMA CC probes on the final image.
  Earlier SCR run BPmnIK had an ARD video CC gap at 64 s and a multi-PID
  interruption in tagesschau24-9 at 11-12 s (PCR step 670 ms). Neither
  reproduced with probes; the source of the losses remains unknown.
- [x] Stage 119 RAM tests, Astra 19.2°E via Kathrein EXR 1512: four
  independent feeds with FE4 retunes (matrix1), then all 16 tuner/plane
  routes with fixed switch outputs (quattro1). No CC gaps in either run.
  A physical Quattro LNB was not tested.
- [ ] Release image: repeat conventional SAT (no -u, -j or -Q) with four independent feeds
  simultaneously. Check H/V and low/high tone. Retune within the same
  band and across bands, close one FE and check CC on all three peers.
  Confirm voltage off at shutdown. Repeat SCR and JESS on the same build.
- [ ] Disclose untested multi-satellite switching and physical Quattro LNB
  operation in the release notes.
- [ ] Verify axe-report on SH4 during recording and check report redaction.
- [x] Compared build 25 and legacy-2.6 defaults and init paths with release
  100. See [upgrade notes](README.md#upgrading-from-linux-26). Neither boot
  path mounts a control volume. Hook and cron markers are inactive; key-only
  SSH requires existing NAND keys. No automatic CFGVER conversion.
- [x] Module import checks the running release, name, vermagic and dependency
  index before activating RAM updates. NFS_SHARE uses NFSv3 TCP with locking;
  NFSD and the USB export client are separate settings. Cron waits up to
  30 s for configured ntpd; NAND scheduling uses ntpd events, not crond.
- [x] Host tests: debug/test-config-migrate.sh, test-gain.sh,
  test-satip-modes.sh, test-report.sh, test-nand-health.sh and
  test-playlist.sh with native BusyBox httpd.
- [x] Separate NAND opt-ins for root crontab import and boot hooks.
  Host fixtures: `sh debug/test-startup.sh`. No implicit USB activation.
- [ ] On SH4 check default-off, explicit early/late hooks, localboot fallback,
  cron after time sync and recovery suppression with harmless RAM markers.
- [ ] Test backup/restore and migration with explicit RO maintenance,
  SSH after reboot, module import and NFS reconnect on the candidate.
- [x] [Kernel delta review](kernel/AUDIT.md) against the STM priority
  findings, including the 6.12.122 SH4 build. Hardware gates below remain open.
- [ ] Check cold and warm boots, including without prior U-Boot network
  activity. Verify stable MAC, link, SSH and Ethernet transfer integrity.
- [ ] Exercise boot and runtime watchdog expiry separately on a recovery-ready
  test unit, outside NAND maintenance. Check reset, recovery and normal reboot.
- [ ] Repeat idle and sustained SSC1 reads under console and network load.
  Check IRQ progress, timer progress, timeouts and empty IRQ diagnostics.
- [ ] Test USB hotplug and safe eject on both ports, including USB serial
  alongside storage. Leave the recovery medium available.
- [ ] Run extended multi-client TS recording under Ethernet load on the
  release build. Check TSIDs, continuity across peer retunes, DMA ring
  counters and network errors. Keep startup and midstream findings separate.
- [x] Integrated upgrade-fw based on the Stage 116 tool. See
  [Jalle19 #117](https://github.com/Jalle19/satip-axe/pull/117).
  Host tests: debug/test-upgrade-fw.c and debug/test-upgrade-fw.py.
- [x] Flash audit (source and host only): checked RC1 NAND and USB images
  with the host updater and USB script generator. Both rejected the opposite
  target; the USB script matched byte for byte. SH4 updater cross-compiled.
  Simulated device rejection, erase failure, short write/read, mismatched
  data, corrected ECC, inconsistent EUCLEAN and EBADMSG. Lock tests passed.
  This does not establish a working bootcmd, actual MTD geometry, watchdog
  state, recovery path or bootability after a slot write.
- [ ] Verify upgrade-fw on expendable hardware before rollout. Validate
  the image in RAM before erase, target geometry, bad blocks, available RAM,
  watchdog, RO maintenance, readback and failure handling. Never infer the
  target slot from .3; verify bootcmd, updatefw, mtdparts and recovery on .13.
- [x] Clean RC2 build from 0dce5a32 with cached sources. Verified distinct
  USB/NAND names and markers, ZIP contents, script CRCs, fatload filename,
  checksums, NIM version, startup scripts and embedded updater.
  SHA256 for this build only:
  - satip-axe-100-rc2-usb.zip: `0891f5ab0e06ec33b572eb654114e9047123aecf2afc0af6ac6cc4e02e53a9d6`
  - satip-axe-100-rc2-usb.fw: `cd635781a5d08909e6b35347692ecff6355fd060edc1341aa6222eefdbb6c9a7`
  - satip-axe-100-rc2-nand.fw: `726a2f8839461f3684f5b1bcf38116dcb11d48cad4b13ee5c6ff36be999aeafe`
- [x] .13 RC2 USB boot with long FAT filename: USB marker 100, NIM
  100-rc2-21504, NAND config 15, SCR UB1-4 autostart, four frontends,
  0 dB gain, NTP and SSH. check-userspace.sh passed including both HTTP pages.
  The four previously recorded JFFS2 CRC errors remain at the same offsets.
- [ ] Confirm cold power-on if not already tested.
- [x] .13 RC2 direct NAND check: FW1 corrected=110 failed=1 payload=BAD;
  FW2 payload=OK and data both corrected=0 failed=0. No bad blocks reported.
- [x] Do not flash RC2. Both packed initramfs archives placed upgrade-fw
  before /sbin. RC3 (6a01ef17) checks parent order at build time. Checked
  both packed RC3 archives in extraction order; no missing parents.
  USB ZIP SHA256: `633966db1b2bc87104cd7ee7bef39ea57fa1ac202b0dc58ac2fefdb93d6e177b`.
  NAND SHA256: `ce6fe7d544d3a503c1c42baaca4d91e20b445819585f9ccd1edc39f79a0d4e6a`.
- [x] .13 RC3 USB: NIM 100-rc3-21504, /sbin/upgrade-fw executable and
  usage confirmed. Matching NAND image passed on-device RAM validation
  (13668008 bytes, raw 24309284, SHA256, CRCs, gzip, SH32). No slot tested.
- [x] .13 RC3: two identical SPI reads, environment CRC OK. Saved bootcmd
  runs updatefw before booting FW2. Read-only FW1 plan passed: offset
  0x00420000, zero bad blocks, 256 erase blocks, 6674 pages, 13668352
  bytes planned for verification. No flash writes performed.
- [x] .13 RC3 FW1 write: strict readback rejected one ECC correction
  despite identical bytes. Scan located it at partition offset 0x00a19800.
  Refreshed only block 80 (257 total erases, zero errors). Independent
  upgrade-fw verify matched 13668352 bytes without ECC corrections or
  failed pages. FW1, FW2 and data passed axe-nand check.
- [x] .13 FW1 test boot via USB script: NIM 100-rc3-21504, no
  /etc/axe-usb-test, NAND config 15, four frontends, minisatip running.
  Post-boot axe-nand check: FW1, FW2 and data all OK, no ECC corrections.
- [x] .13 RC3 NAND: axe-nand-health --refresh replaced the historical FW1
  alert. Both --show and axe-status reported last_scan=1797508574 with
  FW1, FW2 and data OK, corrected=0 and failed=0.
- [ ] Confirm FW2 still boots without the stick. The test runs on every
  boot with the test idl4k.scr installed on USB. Keep the recovery ZIP.
- [ ] Clean source rebuild, dependency and license review, USB and NAND image
  checksums, documented rollback, then explicit approval before flashing.
