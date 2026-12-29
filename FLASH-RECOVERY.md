# IDL4K flashing and recovery

Check the version of the running updater before proceeding. The hardware
example used 100-rc3. These are **manual checkpoints**, not a script. Stop on any
unexpected result. If a write has already failed, **keep power connected,
stay in the running recovery system and do not boot the target slot**.
Go to [readback failures](#readback-failures).

## What failed?

| Observation | Action |
| --- | --- |
| USB archive or image checksum, header, gzip or CRC fails before writing | Stop. Obtain the correct file and trusted digest again. Do not erase anything. |
| U-Boot reports a bad firmware CRC or Linux does not start | Try the known-good **USB RAM** boot below. Do not assume which slot failed. |
| Login says `previous scan` | Run `axe-nand check` after time synchronization. Use `--ram-only` for a read-only check. Do not repair based on cached results. |
| Firmware `WARNING`, header and payload OK, corrected ECC only | Back up first. See [targeted refresh](#targeted-refresh). |
| Firmware `CRITICAL`, bad header/payload or uncorrectable image page | Do not refresh or clone that image. Preserve the working slot. Only reinstall from a verified NAND image if the target passes all installation checks. |
| `TAIL` | Errors outside the image. Investigate with `axe-nand pages`; do not refresh the image to fix the tail. |
| JFFS2 node or data CRC error, even with DATA OK | See [data recovery](#data-recovery). Do not reflash firmware to fix files. |

## Prepare recovery

1. Confirm this is a supported STx7108 IDL4K. On an older system, first
   follow [SSH and configuration migration](README.md#upgrading-from-linux-26).
   Back up accessible files before the first USB boot. USB Linux mounts
   NAND data read/write by default and needs working settings and SSH keys.
2. Establish the **normal NAND boot target** from the actual U-Boot
   environment. On builds with the SPI reader, boot normal NAND or standard USB with
   `WATCHDOG_RUNTIME="no"`, stop streaming with `axe-satip stop`, then run
   `upgrade-fw show-boot-env`. It checks two SPI reads and the environment CRC
   and reports the saved default, not the running image. It does not
   change the environment or choose a write target. On build 100 or if
   the reader cannot identify the slot, use `printenv bootcmd updatefw mtdparts` at
   the serial U-Boot prompt. Follow referenced variables. On one tested
   box `run updatefw;nboot.jffs2 $load_addr fw2-nand0` means USB first,
   then FW2. Other boxes select FW1. Neither `/proc/cmdline`, a slot's
   health, nor the name `nand-env` proves boot selection. Do not write
   if uncertain. The Linux updater never changes the saved environment.
   The [direct U-Boot procedure](#direct-u-boot-install) explicitly does.
3. Use the [USB RAM boot instructions](README.md#usb-ram-test-no-serial-console-required).
   Prefer a small USB 2.0 stick for both recovery and flashing. Linux may
   mount a stick that the original U-Boot cannot detect.
   Verify the trusted USB ZIP, extract it to the root of the first FAT32
   partition, check `sha256sum -c SHA256SUMS` there and cold boot via USB0.
   The ZIP's `idl4k.scr` loads **USB firmware into RAM**. A slot-test
   script or legacy flashing script with the same name is not recovery.
   Keep the original ZIP and a way to recreate the stick on another host.
4. If USB boot or SSH fails, stop. Check USB0, filenames and bootloader
   output via serial. A broken bootloader, inaccessible configuration or
   missing USB boot command may require separate recovery. Do not try
   blind erase commands. If neither slot is known to boot, get help.

On the receiver as root, confirm the USB marker and inspect the layout:

```sh
cat /etc/axe-usb-test
axe-status
cat /proc/mtd
axe-nand check --ram-only
axe-nand pages
```

Expect FW1 = mtd2, FW2 = mtd3 (32 MiB each), data = mtd4. A complete
scan can exit 1 for a damaged slot. Exit 2 or a busy lock means incomplete:
wait for maintenance to finish and retry, never remove the lock.

## Maintenance and backup

Use stable power and an interactive terminal. Boot with
`WATCHDOG_RUNTIME="no"` on standard USB or, for updates after build 100,
the normally booted NAND image. Never use the forced
`usb-wdt` variant. Confirm `cat /tmp/axe-runtime-wdt` says exactly
`off` (not `skipped`, `failed` or `stopped`) and `axe-status` says
`WDT module: unloaded`. Stop recording clients and other users of data first.

```sh
axe-satip stop
cat /proc/axe_live
axe-data ro
axe-data status
```

Expect LIVE disabled, JFFS2 **ro**, FLEX `all_rw=Y`, no driver errors.
The mount flag does not protect raw MTD. Do not bypass failed checks.

Example on the receiver using an **already mounted, trusted external**
NFS share. Check the actual server, free space and write access first.
Never put backups on the NAND being repaired. Backups contain secrets.

```sh
mount | grep ' on /mnt/mnt '
df -h /mnt/mnt
```

Only continue if this is the intended external mount. Use a new private
directory. Check each command; a partial backup is not a recovery image.

```sh
umask 077
mkdir /mnt/mnt/axe-backup && cd /mnt/mnt/axe-backup
pwd
```

Stop unless directory creation succeeded and `pwd` shows the new external
directory. A failed `cd` would leave you writing to the wrong filesystem.

```sh
tar czf data.tar.gz -C /mnt/data .
cat /dev/mtd4ro > data.bin
cat /dev/mtd0ro > env.bin
cat /dev/mtd1ro > system.bin
cat /dev/mtd2ro > fw1.bin
cat /dev/mtd3ro > fw2.bin
sync
tar tzf data.tar.gz >/dev/null
cmp /dev/mtd4ro data.bin
sha256sum data.tar.gz data.bin env.bin system.bin fw1.bin fw2.bin > SHA256SUMS
sha256sum -c SHA256SUMS
cd /
```

Verify the archive on another computer and check important files against
known-good copies. Compare the working firmware dump with its device too.
These reads do not save spare bytes or SPI flash. In particular,
`env.bin` is not a backup of the SPI U-Boot environment. Do not write
these dumps back as firmware. A damaged slot dump is evidence,
not trusted firmware, even if its backup checksum passes.

## Direct U-Boot install

**Unlike the Linux updater, these scripts run automatically at boot.**
This route does not require Linux or `upgrade-fw`. All five scripts can
write NAND and select the target slot without interactive confirmation.
Use only with serial console, stable power, external backups, a tested USB
RAM recovery stick and an independent way to recover the SPI environment.
Power loss during `saveenv` can affect USB recovery too.

| Script to copy as `idl4k.scr` | Target | Behavior |
| --- | --- | --- |
| `flash-inactive-fw1.scr` | FW1 | Refuse if FW1 is the default |
| `flash-inactive-fw2.scr` | FW2 | Refuse if FW2 is the default |
| `flash-rotate.scr` | Opposite of saved default | Rewrite and switch on every boot |
| `flash-fw1.scr` | FW1 | Erase and rewrite every boot |
| `flash-fw2.scr` | FW2 | Erase and rewrite every boot |

Prefer the fixed inactive-only scripts. The two unconditional fixed-slot
scripts can destroy the working default if power fails. Rotation selects
the opposite of the saved NAND default, not the last image booted via USB.
For example, starting from FW2 it writes FW1 and selects FW1. **Booting
again with the same stick writes FW2, destroying the previous fallback.**
All five require a recognized USB-first boot command.

1. Complete the backup and slot identification steps above. Confirm the
   working default slot and standard rev47 partition map, USB-first
   `updatefw`, `autostart=yes` and `load_addr=0x84000000`. Check that
   `printenv updatefw` loads and executes `idl4k.scr` from USB. The scripts
   check only that this variable exists: rev47 cannot reliably compare
   its embedded quotes. Confirm no bad
   blocks in the target (both slots for rotation) with `nand bad` at the U-Boot console. The script
   cannot enforce this check or diagnose corrected ECC like Linux. A failed
   initial target read does **not** prevent erase. Prefer the Linux updater
   below if in doubt. Never attempt this on an unknown layout.
2. Verify the NAND ZIP against its trusted digest, extract on a computer
   and run `sha256sum -c SHA256SUMS`. Use a separate blank FAT32 stick.
   Copy the unchanged `satip-axe-BUILD-nand.fw` to its root. Choose **one**
   script from the table in that same archive and copy it to the root as
   `idl4k.scr`. None of the five original filenames runs automatically.
3. Cold boot with this stick in USB0. The script checks the boot command,
   partition map, file length, build-specific CRC32 and uImage integrity.
   Only the inactive-only scripts skip programming an identical image.
   Otherwise the script erases the entire
   target slot, writes the page-padded image and compares a fresh readback
   byte for byte. Only after verification, and only if switching slots,
   it saves `bootcmd=run updatefw;nboot.jffs2 $load_addr fwN-nand0`.
   It leaves `bootargs` and the USB recovery command unchanged.
4. Monitor serial output. Inactive-only scripts reset after selection.
   The unconditional and rotation scripts boot the USB image in RAM
   after a byte-for-byte match with the verified NAND readback
   directly to avoid an immediate reflash loop. **Any subsequent reset
   with one of these scripts still present can flash again**, including a watchdog reset.
   Remove the flash stick after shutdown and
   confirm a normal boot without USB. Do not reuse the armed stick.
   On failure, do not assume a successful login proves installation:
   U-Boot may continue with the old slot. Inspect the environment and
   readback before retrying. Do not interrupt power during any write.

## Activate without reflashing

After build 100, use `only-activate-fw1.scr` or `only-activate-fw2.scr`
from the exact NAND ZIP used for installation. Follow the same backup,
partition, bad-block and USB precautions as above. Copy only the chosen
script as `idl4k.scr`. It reads the target from NAND, checks the packaged
image CRC and uImage checksums, then saves the new boot command and resets.
It never erases or programs NAND. If already selected, it skips the change.
Remove the stick after boot and confirm the saved default. A failed
environment save can still affect recovery.

## Install firmware

Prefer the non-default slot. Build 100 requires the USB boot above and
independent slot identification. On builds with `upgrade-fw show-boot-env`,
normal NAND boot is also supported: keep tested USB recovery available,
skip the USB boot and marker check, and complete maintenance and backups.
Both plan and write check the saved default, not a manual boot override.
Writing the running image is possible because Linux runs from RAM.
Replacing the default leaves no automatic fallback if programming fails.
Use the matching **NAND** image, never the USB image. Transfer it from
your computer to the receiver's RAM. Replace `BUILD` in both filenames
below with the exact available NAND build. Do not rename a USB image.

```sh
scp satip-axe-BUILD-nand.fw root@RECEIVER:/var/run/
```

On the receiver replace the placeholders with `fw1` or `fw2` and the
trusted 64-character lowercase SHA256 of that exact NAND build. Do not derive the
expected digest from the transferred file.

**Build 101 and later (running updater):** after the read-only backup above,
run `axe-data rw` and confirm writable JFFS2 with `axe-data status`. Keep data
users stopped. Build 100 instead requires the read-only mount throughout.

```sh
cd /var/run
slot=REPLACE_WITH_INACTIVE_SLOT
image=satip-axe-BUILD-nand.fw
digest=REPLACE_WITH_TRUSTED_SHA256
upgrade-fw image "$image" "$digest"
upgrade-fw plan "$slot" "$image" "$digest"
```

Both must pass. Check the printed partition name, offset (FW1 0x00420000,
FW2 0x02420000), zero bad blocks and size. The next command **erases all
256 blocks of that slot**. It does not select the next boot slot.

```sh
upgrade-fw write "$slot" "$image" "$digest"
```

Confirm only the intended target (`ERASE-fw1` or `ERASE-fw2`; newer builds
require `ERASE-DEFAULT-fw1` or `ERASE-DEFAULT-fw2` for the saved default).
Starting with build 101, confirmation queues a persistent NAND check and
remounts data read-only before erasing. The updater restores writable data
only after successful verification. If restoration fails, check `axe-data status`
instead of repeating the flash.
Even an interrupted update can leave a check pending. Keep power
connected. Expect `PASS programmed and verified; no reboot`. On failure
follow the next section. On success go to [final verification](#final-verification).

## Readback failures

Do not reboot, repeatedly erase, mark blocks bad or disable strict checks.
Save the exact output. With the original image still in RAM:

```sh
axe-data status
axe-nand check
axe-nand pages
upgrade-fw verify "$slot" "$image" "$digest"
```

If erase/program failed, pages differ, reads fail, CRCs are bad or FLEX
reports errors, stop and collect diagnostics. Do not use refresh to
reconstruct missing bytes. A newly written image may require a new
installation after investigating the failure.

If **only** `corrected` is nonzero, `different_pages=0` and
`failed_pages=0`, the corrected bytes match but the strict test failed.
Proceed only with valid header and payload and no uncorrectable errors.

## Targeted refresh

Use the same backup and maintenance precautions as above. If starting
here, set `slot`, `image` and `digest` as in [installation](#install-firmware).
Use the exact original NAND build for this slot, not a newer release.
First compare with `upgrade-fw verify "$slot" "$image" "$digest"` and
apply the [readback criteria](#readback-failures).

```sh
axe-nand verify "$slot"
```

Require both passes to report `mismatched_blocks=0`. Otherwise stop and
investigate. This compares reads, not the original distribution image.
An intermittent ECC correction can change the per-page correction map
even when `data_changed=0`. The repair planner uses the union of affected
blocks across three reads; it does not relax the byte comparison or
post-write ECC check. Do not treat every mismatch as harmless.

```sh
axe-nand repair "$slot"
```

Review the three-read comparison and listed 128 KiB blocks before typing
`REPAIR`. Cancel if unexpected. After `Firmware verified.` repeat final
verification. If the correction returns, stop; do not loop repairs.

Example: on one RC3 test unit the first write matched byte for byte but
required one ECC correction at FW1 partition offset 0x00a19800. Refreshing
only block 80 cleared it. Independent verification and a post-boot scan
were clean. This is not a guarantee of lasting NAND health.

## Final verification

```sh
upgrade-fw verify "$slot" "$image" "$digest"
axe-nand check
axe-data status
```

Require `PASS read-only verify`, zero different, corrected and failed
pages, target status OK and no FLEX errors. Review other partitions too.
Do not boot a failed target.

**Boot is separate from writing with the Linux updater.** Keep the USB RAM
recovery stick intact. Without it U-Boot uses its saved selection. On the
tested FW2-default unit only, [the FW1 test script](debug/pack-fw1-test.py)
temporarily loads FW1 via USB. Unlike the flash scripts it does not save
a new default. If no verified way to select the target exists, stop here.

After shutdown, prepare the appropriate boot medium. If the test fails,
restore the original USB RAM ZIP on a computer and boot from USB0.
To return to the known-working default, cold boot without the test stick.
After a successful NAND boot check:

```sh
axe-status
cat /sys/module/idl4k_nim/version
test ! -e /etc/axe-usb-test && echo "No USB RAM marker"
axe-nand-health --show
```

Wait for any pending scan. If no current report is available (for example
after a build 100 update or with automatic checks disabled), run `axe-nand check`.

Check the expected build as well as marker absence; neither identifies
the slot by itself. With synchronized time and writable NAND data,
`axe-nand check` saves the report and restarts the automatic interval.
If the report stayed in RAM, run `axe-nand-health --refresh` once those
conditions are met. Confirm the timestamp with `axe-nand-health --show`.
Restore the intended watchdog and service settings after maintenance.

## Data recovery

ECC protects NAND reads. JFFS2 checks filesystem nodes separately.
An old or incomplete node may fail CRC even when ECC is clean. Save
`dmesg | grep -i jffs2`, back up readable files externally and compare
affected files against known-good copies. On the host use
`python3 debug/axe-jffs2-boundary.py --paths RECEIVER HEX_OFFSET`
with a JFFS2 partition-relative offset. Current paths are clues, not
proof that the current file is corrupt. Restore damaged files only from
trusted backups. Do not erase data or run firmware repair for node CRCs.

For **correctable DATA ECC only**, complete maintenance and backup first.
Require no failed reads, about 60 MiB free RAM and an intact recovery path.
Run `axe-nand verify data` with data read-only. Only if the three reads
agree and the plan is understood, run `axe-nand repair data` and confirm
with `REPAIR`. This does not fix filesystem CRCs. Leave data read-only.
On success verify again and compare with the exact pre-repair backup
(`cmp /dev/mtd4ro /mnt/mnt/axe-backup/data.bin`). **Reboot before reuse**
via a known-good boot path. On failure stay in recovery; do not remount.

For unresolved errors include the failing command, scan and page results,
and a reviewed [support report](README.md#reporting-receiver-problems).
Never publish NAND dumps, SPI backups, credentials or private keys.
