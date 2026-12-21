#!/bin/sh
# Exercise cron and the fallback clock with simulated delays, no flash access.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
sed -e "s|/var/run/axe-time|$t/clock|g" \
    -e 's|exec /bin/axe-cron|echo cron >> events|' \
    -e 's|exec /bin/nice -n 19 /bin/axe-nand-health --boot|scan|' \
    -e 's|/bin/nice -n 19 /bin/axe-nand-health --boot|scan|' \
    rootfs/bin/axe-time > "$t/time"
cd "$t"
logger() { :; }
scan() { echo scan >> events; }
sleep() {
    echo "$1" >> delays
    if [ "$1" = "$sync_at" ]; then mkdir clock/ready; fi
}
simulate() (
    sync_at=$1
    : > events
    : > delays
    set -- cron
    . ./time
    wait
    grep -qx cron events
)
simulate never
grep -qx scan events
test ! -s delays
mkdir clock
simulate never
test "$(grep -cx 1 delays)" = 30
grep -qx 270 delays
grep -qx scan events
simulate 270
test "$(cat events)" = cron
rmdir clock/ready
simulate 1
test "$(cat events)" = cron
test "$(cat delays)" = 1
echo 'PASS disabled, unavailable, late and early NTP with independent cron startup'
