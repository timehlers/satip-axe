#!/bin/sh
# Separate NFS profile for the receiver with swapped SCR bands B and D.
set -eu
cd "$(dirname "$0")"
case "${1-}" in ''|--check) ;; *) echo "Usage: sh run-3.sh [--check]" >&2; exit 2 ;; esac
awk '$2=="/mnt/mnt" && $3=="nfs" && ("," $4 ",") !~ /,noexec,/ {ok=1}
     END {exit !ok}' /proc/mounts || { echo "Executable NFS mount missing" >&2; exit 1; }
sha256sum -c SHA256SUMS
grep -q '^enabled=1 slots=0,3,2,1 .* input=1 ' /proc/axe_sec &&
grep -q '^MINISATIP_OPTS=".*-u 0:0-1210,1:3-2040,2:2-1680,3:1-1420[ "].*' /etc/axe-active.config ||
    { echo "Expected SCR input 1 and bands 1210/2040/1680/1420" >&2; exit 1; }
exec 9>/var/run/axe-vdr.lock
flock -n 9 || exit 1
profile=$PWD/config-3
bands() { printf '%s\n' '1:' '0 1210' '2:' '3 2040' '3:' '2 1680' '4:' '1 1420'; }
if [ ! -e "$profile" ]; then
    mkdir "$profile"
    for file in channels.conf sources.conf diseqc.conf setup.conf svdrphosts.conf; do
        cp "config/$file" "$profile/"
    done
    bands > "$profile/scr.conf"
fi
test "$(cat "$profile/scr.conf")" = "$(bands)" || { echo "Unexpected config-3/scr.conf" >&2; exit 1; }
mkdir -p video cache-3
for dir in video cache-3 config-3; do
    probe=$(mktemp "$dir/.write-test.XXXXXX") || exit 1
    rm "$probe"
done
export FONTCONFIG_FILE="$PWD/fonts.conf"
if [ "${1-}" = --check ]; then
    ./vdr --version
    echo "PASS NFS execution, writable directories and SCR profile. DVB not opened."
    exit 0
fi
grep -qx board /var/run/axe-satip/mini && ! pidof minisatip >/dev/null ||
    { echo "Expected axe-satip board per-fe without minisatip" >&2; exit 1; }
for i in 0 1 2 3; do
    test -c /dev/dvb/adapter$i/frontend0 || exit 1
done
exec ./vdr -c "$profile" -v "$PWD/video" --cachedir="$PWD/cache-3" \
    --resdir="$profile" -E "$PWD/cache-3/epg.data" -p 6419 -l 3
