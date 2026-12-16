#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
export t
sed -e "s|/var/run/axe-time|$t/run|g;s|/mnt/data/satip-axe|$t/data|g" \
    -e "s|/etc/axe-active.config|$t/config|g;s|/tmp/axe-profile-ready|$t/profile|g" \
    -e "s|/proc/mounts|$t/mounts|g;s|/proc/mtd|$t/mtd|g" \
    -e "s|/bin/axe-nand check|scan|g" rootfs/bin/axe-nand-health > "$t/script"
cd "$t"
mkdir run data
touch profile config scans
echo 'mtd:nand-data /mnt/data jffs2 rw,nosuid' > mounts
printf 'mtd2: 02000000 00020000 "nand-fw1"\nmtd3: 02000000 00020000 "nand-fw2"\n' > mtd
date() { echo "$now"; }
logger() { echo "$*" >> messages; }
scan() {
    echo x >> scans
    echo "/dev/mtd2ro bad_blocks=0 corrected=$bits failed=0 header=OK payload=OK"
    [ "$status" != 2 ] || return 2
    echo "/dev/mtd3ro bad_blocks=0 corrected=0 failed=$status header=OK payload=OK"
    return "$status"
}
check() ( . ./script )
now=1728000000 bits=0 status=0
check
test ! -s scans
mkdir run/ready
check
test "$(head -1 data/nand-health)" = "$now"
check
now=$((now + 29 * 86400))
check
test "$(wc -l < scans)" = 1
now=$((now + 86400))
bits=3
check
grep -q 'daemon.warning.*corrected=3(+3)' messages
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
echo 'PASS NTP gate, due dates, ECC trends, incomplete scan, disable and RO'
