#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
export t
sed -e "s|/var/run/axe-time|$t/clock|g;s|/mnt/data/satip-axe|$t/data|g" \
    -e "s|/var/run/axe-health|$t/run|g" \
    -e "s|/var/run/axe-nand-stale|$t/stale|g" \
    -e "s|/mnt/data/.axe-nand-recheck|$t/pending|g;s|/var/run/axe-nand.lock|$t/lock|g" \
    -e "s|/etc/axe-active.config|$t/config|g;s|/tmp/axe-profile-ready|$t/profile|g" \
    -e "s|/proc/mounts|$t/mounts|g;s|/proc/mtd|$t/mtd|g" \
    -e "s|/bin/axe-nand check-raw|scan|g" rootfs/bin/axe-nand-health > "$t/script"
cd "$t"
mkdir run data clock
touch profile config scans
echo 'mtd:nand-data /mnt/data jffs2 rw,nosuid' > mounts
printf 'mtd2: 02000000 00020000 "nand-fw1"\nmtd3: 02000000 00020000 "nand-fw2"\nmtd4: 03b60000 00020000 "nand-data"\n' > mtd
date() { echo "$now"; }
logger() { echo "$*" >> messages; }
scan() {
    echo x >> scans
    if [ "$status" = repaired ]; then
        echo "/dev/mtd2ro bad_blocks=0 corrected=109 failed=1 status=CRITICAL"
        echo "/dev/mtd3ro bad_blocks=0 corrected=0 failed=0 status=OK"
        echo "/dev/mtd4ro bad_blocks=0 corrected=0 failed=0 status=OK"
        return 1
    fi
    level=OK
    [ "$bits" = 0 ] || level=WARNING
    echo "/dev/mtd2ro bad_blocks=0 corrected=$bits failed=0 header=OK payload=OK status=$level"
    [ "$status" != 2 ] || return 2
    level=TAIL
    [ "$status" = 0 ] || level=CRITICAL
    echo "/dev/mtd3ro bad_blocks=0 corrected=1 failed=$status header=OK payload=OK status=$level"
    echo "/dev/mtd4ro bad_blocks=0 corrected=8 failed=0 blocks=1 status=WARNING"
    return "$status"
}
check() ( set --; . ./script )
now=1728000000 bits=0 status=0
sh script --show | grep -q 'waiting for NTP'
check
test ! -s scans
mkdir clock/ready
check
test "$(head -1 data/nand-health)" = "$now"
grep -q 'daemon.warning.*mtd4ro.*corrected=8' messages
sh script --alerts > alerts
grep -q 'Back up /mnt/data' alerts
grep -q 'Outside image' alerts
grep -q 'axe-nand repair data (reboot required)' alerts
if grep -q 'axe-nand repair fw' alerts; then exit 1; fi
check
now=$((now + 29 * 86400))
check
test "$(wc -l < scans)" = 1
now=$((now + 86400))
bits=3
check
grep -q 'daemon.warning.*corrected=3(+3)' messages
sh script --alerts | grep -q 'axe-nand verify fw1'
sh script --alerts | grep -q 'axe-nand repair fw1'
cp data/nand-health old
echo 'NAND_CHECK_DAYS="1"' > config
now=$((now + 2 * 86400))
status=2
if check; then exit 1; fi
cmp old data/nand-health
status=1
check
grep -q 'daemon.err.*failed=1' messages
test "$(head -1 data/nand-health)" = "$now"
now=$((now + 86400))
echo 'NAND_CHECK_DAYS="0"' > config
check
echo 'NAND_CHECK_DAYS="1"' > config
echo 'mtd:nand-data /mnt/data jffs2 ro,nosuid' > mounts
check
test "$(wc -l < scans)" = 4
rm run/health-day run/health-scanned
echo 'mtd:nand-data /mnt/data jffs2 rw,nosuid' > mounts
echo 'NAND_CHECK_DAYS="30"' > config
check
test "$(wc -l < scans)" = 4
mkdir pending
check
test ! -d pending
test "$(wc -l < scans)" = 5
sed -i '4s/status=WARNING/status=CRITICAL/' data/nand-health
sh script --alerts > alerts
grep -q 'Do not refresh' alerts
if grep -q 'axe-nand repair data' alerts; then exit 1; fi
touch stale
sh script --alerts | grep -q 'stale after maintenance'
status=2
if check; then exit 1; fi
test -f stale
status=0
check
test ! -e stale
echo 'NAND_CHECK_DAYS="0"' > config
sh script --show | grep -q 'checks disabled'
echo 'NAND_CHECK_DAYS="30"' > config
sed -i '2s/status=WARNING/status=CRITICAL/;3s/status=TAIL/status=WARNING/;4s/status=WARNING/status=OK/' data/nand-health
rm run/health-day run/health-scanned
sh script --alerts > alerts
grep -q '^  fw1 CRITICAL corrected=3 failed=0 Verify: axe-nand verify fw1$' alerts
grep -q '^  fw2 WARNING corrected=1 failed=0 Verify: axe-nand verify fw2$' alerts
test "$(grep -c 'NAND previous scan' alerts)" = 1
grep -q 'current check: axe-nand check' alerts
if grep -q 'data OK' alerts; then exit 1; fi
sed -i '2s/status=CRITICAL/status=WARNING/' data/nand-health
sh script --alerts > alerts
test "$(grep -c 'WARNING corrected=' alerts)" = 2
sed -i '2s/status=WARNING/status=CRITICAL/' data/nand-health
if grep -q 'axe-nand repair' alerts; then exit 1; fi
sh script --show | grep -q 'fw2 WARNING .*axe-nand verify fw2'
check
test ! -f run/health-scanned
mkdir pending
status=2
if check; then exit 1; fi
test -d pending
test ! -e run/health-scanned
status=repaired
check
test ! -d pending
test -f run/health-scanned
check_again() ( set -- --refresh; . ./script )
check_again
grep -Fq 'daemon.notice -t axe-nand /dev/mtd3ro bad_blocks=0(+0) corrected=0(+0) failed=0(+0) status=OK' messages
sh script --alerts > alerts
grep -q '^NAND last_scan=.* fw1 CRITICAL' alerts
grep -q 'Do not boot this slot' alerts
sh script --show > report
grep -q 'fw2 OK corrected=0 failed=0' report
grep -q 'data OK corrected=0 failed=0' report
boot() ( set -- --boot; . ./script )
mv run previous
rmdir clock/ready clock
cp data/nand-health saved
: > scans
now=42
echo 'NAND_CHECK_DAYS="0"' > config
boot
echo 'NAND_CHECK_DAYS="30"' > config
echo 'tmpfs /mnt/data tmpfs rw,nosuid' > mounts
boot
test ! -s scans
echo 'mtd:nand-data /mnt/data jffs2 rw,nosuid' > mounts
status=2
if boot; then exit 1; fi
test ! -e run/boot-report
status=1
boot
test ! -d clock
sh script --show | grep -q '^NAND last_scan=boot .*fw2 CRITICAL'
sh script --alerts | grep -q '^NAND last_scan=boot .*data WARNING'
boot
mkdir clock
boot
mkdir clock/ready
now=1800000000
check
boot
test "$(wc -l < scans)" = 2
cmp saved data/nand-health
now=$((now + 86400))
check
test "$(wc -l < scans)" = 3
test ! -e run/boot-report
test "$(head -1 data/nand-health)" = "$now"
echo 'PASS NTP scheduling, ECC trends, incomplete scan, disable, RO, boot fallback and late sync'
manual_check() ( set -- --check; . ./script )
cp data/nand-health saved
rm run/health-scanned
bits=20 status=0
( set -- --ram-only; . ./script ) > result
cmp saved data/nand-health
rmdir clock/ready
manual_check > result
cmp saved data/nand-health
mkdir clock/ready
echo 'mtd:nand-data /mnt/data jffs2 ro,nosuid' > mounts
manual_check > result
cmp saved data/nand-health
echo 'mtd:nand-data /mnt/data jffs2 rw,nosuid' > mounts
now=$((now + 3600))
manual_check > result
grep -q 'corrected=20' data/nand-health
test "$(head -1 data/nand-health)" = "$now"
mv run manual_previous
sh script --login | grep -q 'fw1 WARNING corrected=20'
count=$(wc -l < scans)
check
test "$(wc -l < scans)" = "$count"
manual_check > result
cp data/nand-health saved
grep -q 'corrected=20' result
sh script --alerts | grep -q '^NAND manual .*fw1 WARNING corrected=20'
cmp saved data/nand-health
status=2
manual_check > result && exit 1 || test "$?" = 2
sh script --alerts | grep -q '^NAND manual .*fw1 WARNING corrected=20'
cmp saved data/nand-health
status=repaired
manual_check > result && exit 1 || test "$?" = 1
sh script --alerts | grep -q '^NAND manual .*fw1 CRITICAL'
grep -q "corrected=109 failed=1" data/nand-health
mkdir pending
check
test ! -e run/manual-report
echo 'PASS manual persistence, reboot, RAM-only, unsynced and RO fallback; incomplete scans preserve the previous report'
sed -i '2s/corrected=109 failed=1 status=CRITICAL/corrected=0 failed=0 status=OK/' data/nand-health
test -z "$(sh script --alerts)"
sh script --login > login
grep -q '^NAND OK .*this boot, .* UTC$' login
grep -Fxq 'For a current check: axe-nand check (use --ram-only to avoid saving)' login
rm run/health-scanned
sh script --login | grep -q '^NAND OK .*saved scan before boot, .* UTC$'
touch stale
if sh script --login | grep -q '^NAND OK'; then exit 1; fi
rm stale
sed -i '4d' data/nand-health
if sh script --login | grep -q '^NAND OK'; then exit 1; fi
echo 'PASS login-only NAND summary for complete clean reports'
sed -i '2s/corrected=0 failed=0 status=OK/corrected=374 failed=1 status=CRITICAL/' data/nand-health
echo '/dev/mtd4ro bad_blocks=0 corrected=13 failed=0 blocks=2 status=WARNING' >> data/nand-health
sh script --login > login
grep -q 'Do not boot this slot' login
grep -q 'Inspect: axe-nand pages data' login
grep -q 'If confirmed by a new check: axe-nand repair data' login
grep -q 'remounts /mnt/data read-only until reboot' login
if grep -q 'repair fw1' login; then exit 1; fi
mkdir pending
rmdir clock/ready
sh script --login > login
grep -q 'boot check pending' login
grep -q 'fw1 CRITICAL' login
if grep -Eq 'refresh|axe-nand check|repair data|data WARNING' login; then exit 1; fi
(
    exec 8>run/health.lock
    flock -n 8
    sh script --login > login
    if grep -q 'scan in progress' login; then exit 1; fi
    exec 9>run/scan.lock
    flock -n 9
    sh script --login > login
    grep -q 'scan in progress' login
    grep -q 'fw1 CRITICAL' login
    if grep -Eq 'refresh|axe-nand check|repair data|data WARNING' login; then exit 1; fi
)
sh script --show > result
if grep -q 'scan in progress' result; then exit 1; fi
rmdir pending
mkdir clock/ready
sed -i '4s/failed=0 blocks=2 status=WARNING/failed=1 blocks=2 status=CRITICAL/' data/nand-health
sh script --login > login
grep -q 'Do not refresh' login
if grep -q 'repair data' login; then exit 1; fi
status=0
manual_check > result
grep -q '^data: /dev/mtd4ro' result
grep -q 'Optional: axe-nand repair data' result
echo 'PASS per-partition guidance for historical and manual checks'
