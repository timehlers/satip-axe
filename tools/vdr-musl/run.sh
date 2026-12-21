#!/bin/sh
# Foreground recorder for the .13 SCR layout only.
set -eu
cd "$(dirname "$0")"
grep -q ' /mnt/mnt nfs' /proc/mounts || { echo "NFS missing" >&2; exit 1; }
grep -q '^enabled=1 slots=4,1,2,3 .* input=1 ' /proc/axe_sec &&
grep -qx board /var/run/axe-satip/mini &&
grep -q '0:4-1175,1:1-1025,2:2-1075,3:3-1125' /etc/axe-active.config ||
    { echo "Expected .13 SCR and axe-satip board per-fe" >&2; exit 1; }
for i in 0 1 2 3; do
    test -c /dev/dvb/adapter$i/frontend0 || exit 1
done
mkdir -p video cache
test -w video && test -w cache && test -w config || { echo "Check NFS write access" >&2; exit 1; }
exec 9>/var/run/axe-vdr.lock
flock -n 9 || exit 1
export FONTCONFIG_FILE="$PWD/fonts.conf"
exec /var/run/axe-vdr -c "$PWD/config" -v "$PWD/video" --cachedir="$PWD/cache" \
    --resdir="$PWD/config" -E "$PWD/cache/epg.data" -p 6419 -l 3
