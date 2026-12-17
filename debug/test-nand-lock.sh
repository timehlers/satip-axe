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
    if flock -n "$t/lock" sh "$t/$name"; then exit 1; fi
    printf 'exec sh "%s/delay"\n' "$t" >> "$t/$name"
    printf 'if flock -n "%s/lock" true; then exit 1; fi\n' "$t" > "$t/delay"
    sh "$t/$name"
    flock -n "$t/lock" true
done
echo 'PASS maintenance blocks shutdown and inherited shutdown lock excludes writers'
