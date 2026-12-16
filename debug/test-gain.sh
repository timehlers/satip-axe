#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/functions" "$tmp/config"; rmdir "$tmp"' EXIT
sed -n '/^gain_db() {/,/^}/p; /^insert_nim() {/,/^}/p' rootfs/sbin/axe-dvb |
    sed "s@/etc/axe-active.config@$tmp/config@g" > "$tmp/functions"
. "$tmp/functions"
test "$(gain_db)" = 16
for n in 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17; do
    for suffix in '' dB; do
        printf '#STV6210_BAMP="0"\nSTV6210_BAMP="%s%s" # legacy\r\n' "$n" "$suffix" > "$tmp/config"
        test "$(gain_db)" = "$((n / 2 * 2))"
    done
done
for bad in 18 -1 2.5 '4db' '$(false)' ''; do
    printf 'STV6210_BAMP="%s"\n' "$bad" > "$tmp/config"
    test "$(gain_db 2>/dev/null)" = 16
done
printf 'STV6210_BAMP="0"\nSTV6210_BAMP="2"\n' > "$tmp/config"
test "$(gain_db 2>/dev/null)" = 16
echo 'STV6210_BAMP="0dB"' > "$tmp/config"
modinfo() { [ "$3" = new ] && echo 'bamp_db:uint'; }
insmod() { echo "$*"; }
test "$(insert_nim old)" = old
test "$(insert_nim new)" = "new bamp_db=0"
echo 'PASS legacy gain parsing, defaults and RAM module compatibility'
