#!/bin/sh
set -eu
umask 022
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
export t
mkdir "$t/etc" "$t/etc/sysconfig"
sed -e 's|/etc/axe-lib/|/bin/|g' -e 's|^export PATH=.*|export PATH=$t:$PATH|' \
    -e 's|/var/run/|$t/|g;s|/etc/|$t/etc/|g;s|/proc/mounts|$t/mounts|g' \
    -e 's|/sbin/chrony|$t/chrony|g;s|/bin/axe-|$t/axe-|g;s|/bin/nice -n 19 ||g' \
    -e 's|^    ) </dev/null \&|    ) </dev/null|' \
    -e 's|2>\&1 \&$|2>\&1|' rootfs/bin/axe-time > "$t/time"
cd "$t"
printf '%s\n' 'startup_check() { :; }' 'trusted_node() { :; }' > axe-startup
printf '%s\n' '#!/bin/sh' 'echo "inet 192.0.2.1"' > ip
printf '%s\n' '#!/bin/sh' 'echo "$*" >> "$t/args"' > chronyd
printf '%s\n' '#!/bin/sh' 'cat "$t/tracking"' > chronyc
printf '%s\n' '#!/bin/sh' 'echo "check $*" >> "$t/checks"' > axe-nand-health
printf '%s\n' '#!/bin/sh' 'touch "$t/cron"' > axe-cron
printf '%s\n' '#!/bin/sh' 'exit 0' > logger
printf '%s\n' '#!/bin/sh' 'case "$1" in 900|30) exit 1 ;; esac' > sleep
chmod +x ip chronyd chronyc axe-nand-health axe-cron logger sleep
echo 'mtd:nand-data /mnt/data jffs2 rw,nosuid' > mounts
sh time start -
test ! -e args
sh time cron
grep -qx 'check --boot' checks
echo 'Stratum : 0
Leap status : Not synchronised' > tracking
# The mock sleep terminates the otherwise permanent monitor.
sh time start time.google.com || test "$?" = 1
grep -qx 'server time.google.com iburst' etc/chrony.conf
grep -q '^driftfile ' etc/chrony.conf
if command -v /usr/sbin/chronyd >/dev/null; then
    /usr/sbin/chronyd -p -f "$t/etc/chrony.conf" >/dev/null
fi
test ! -d axe-time/ready
grep -qx chronyd-unsynced axe-time/status
test "$(stat -c %a chrony)" = 700
chmod 755 chrony
sh time cron
test "$(grep -c 'check --boot' checks)" = 2
echo 'Stratum : 2
Leap status : Normal' > tracking
mv axe-time previous
echo 'tmpfs /mnt/data tmpfs rw,nosuid' > mounts
sh time start 192.0.2.123 || test "$?" = 1
grep -qx 'server 192.0.2.123 iburst' etc/chrony.conf
if grep -q '^driftfile ' etc/chrony.conf; then exit 1; fi
test -d axe-time/ready
test "$(stat -c %a chrony)" = 700
grep -q '^chronyd-synced ' axe-time/status
sh time cron
test "$(wc -l < checks)" = 3
test "$(wc -l < args)" = 2
mv axe-time synced
mv tracking unavailable
sh time start 192.0.2.123 || test "$?" = 1
grep -qx chronyd-unreachable axe-time/status
test ! -d axe-time/ready
echo 'PASS Chrony socket permissions, config, disabled, unreachable, unsynced, synced, cron and NAND triggers'
