#!/bin/sh
# Stop at a sentinel before the first real operation, even on regression.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
guard() {
    file=$1
    marker=$2
    shift 2
    awk -v marker="$marker" 'index($0, marker)==1 {print "exit 99"; found=1; exit} {print} END {exit !found}' "$file" > "$t/probe"
    rc=0
    sh "$t/probe" "$@" > "$t/log" 2>&1 || rc=$?
    test "$rc" = 0 || test "$rc" = 2
    test -s "$t/log"
}
for arg in --help -h --invalid; do
    guard rootfs/bin/axe-config 'hostname ' "$arg"
    guard rootfs/bin/axe-runtime-wdt 'p=/sys/' "$arg"
    guard rootfs/bin/halt 'cd /' "$arg"
    guard rootfs/bin/reboot 'cd /' "$arg"
    guard rootfs/sbin/axe-satip 'export PATH' "$arg"
    guard rootfs/sbin/axe-dvb 'export PATH' "$arg"
done
guard rootfs/bin/axe-config 'hostname '
guard rootfs/bin/axe-runtime-wdt 'p=/sys/'
guard rootfs/sbin/axe-satip 'export PATH' stop --help
guard rootfs/sbin/axe-dvb 'export PATH' unload --help
echo 'PASS CLI guards before configuration, watchdog, power and service operations'
