#!/bin/sh
# Exercise only the guards. No power, MTD or service operations.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
for name in halt reboot; do
    sed -e "s|/var/run/axe-nand.lock|$t/lock|g" \
        -e '/^if \[ -d /,$d' "rootfs/bin/$name" > "$t/$name"
    grep -q '^flock -n 7 ' "$t/$name"
    printf 'exec sh "%s/delay"\n' "$t" >> "$t/$name"
    printf 'if flock -n "%s/lock" true; then exit 1; fi\n' "$t" > "$t/delay"
    exec 8>"$t/lock"
    flock -n 8
    timeout 5 sh "$t/$name" 8>&- 2>"$t/wait" &
    pid=$!
    n=0
    until grep -q 'Waiting for NAND lock' "$t/wait"; do
        n=$((n+1))
        [ "$n" -lt 100 ] || exit 1
        sleep 0.02
    done
    kill -0 "$pid"
    exec 8>&-
    wait "$pid"
    flock -n "$t/lock" true
done
sed -e "s|/var/run/axe-nand.lock|$t/lock|g" \
    -e '/^case /i mount() { exit 99; }' rootfs/sbin/axe-data > "$t/axe-data"
for mode in ro rw; do
    if flock -n "$t/lock" sh "$t/axe-data" "$mode" 2>"$t/error"; then exit 1; fi
    grep -Fq "NAND busy: cannot remount /mnt/data $mode" "$t/error"
done
echo 'PASS busy NAND remounts fail with diagnostics'
echo 'PASS maintenance blocks shutdown and inherited shutdown lock excludes writers'
