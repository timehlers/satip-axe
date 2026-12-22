#!/bin/sh
# Keep separate NFS profiles for known four-band EN50494 layouts.
set -eu
cd "$(dirname "$0")"
case "${1-}" in ''|--check) ;; *) echo "Usage: sh run-3.sh [--check]" >&2; exit 2 ;; esac
awk '$2=="/mnt/mnt" && $3=="nfs" && ("," $4 ",") !~ /,noexec,/ {ok=1}
     END {exit !ok}' /proc/mounts || { echo "Executable NFS mount missing" >&2; exit 1; }
sha256sum -c SHA256SUMS
mapping=$(awk '/^MINISATIP_OPTS="/ {
    sub(/^MINISATIP_OPTS="/, ""); sub(/".*/, "")
    for (i=1; i<NF; i++) if ($i=="-u") print $(i+1)
}' /etc/axe-active.config)
case "$mapping" in
    0:0-1210,1:3-2040,2:2-1680,3:1-1420) id=3; slots=0,3,2,1 ;;
    0:0-1210,1:1-1420,2:2-1680,3:3-2040) id=1210; slots=0,1,2,3 ;;
    0:0-975,1:1-1025,2:2-1075,3:3-1125) id=975; slots=0,1,2,3 ;;
    *) echo "Unsupported SCR profile" >&2; exit 1 ;;
esac
grep -q "^enabled=1 slots=$slots .* input=1 " /proc/axe_sec ||
    { echo "Expected SCR input 1 and slots $slots" >&2; exit 1; }
exec 9>/var/run/axe-vdr.lock
flock -n 9 || exit 1
profile=$PWD/config-$id
bands() { echo "$mapping" | awk -F, '{for(i=1;i<=NF;i++){split($i,b,/[:-]/); print i ":"; print b[2], b[3]}}'; }
if [ ! -e "$profile" ]; then
    mkdir "$profile"
    for file in channels.conf sources.conf diseqc.conf setup.conf svdrphosts.conf; do
        cp "config/$file" "$profile/"
    done
    bands > "$profile/scr.conf"
    if [ -d config/plugins ]; then
        cp -R config/plugins "$profile/"
    fi
fi
test "$(cat "$profile/scr.conf")" = "$(bands)" || { echo "Unexpected $profile/scr.conf" >&2; exit 1; }
mkdir -p video "cache-$id"
for dir in video "cache-$id" "$profile"; do
    probe=$(mktemp "$dir/.write-test.XXXXXX") || exit 1
    rm "$probe"
done
export FONTCONFIG_FILE="$PWD/fonts.conf"
mode=${1-}
set --
if [ -d config/plugins ]; then
    test -s "$profile/plugins/streamdev-server/streamdevhosts.conf" ||
        { echo "Missing Streamdev client allowlist in $profile" >&2; exit 1; }
    set -- -Pstreamdev-server -Pdvbapi
fi
if [ "$mode" = --check ]; then
    ./vdr "$@" --version
    echo "PASS NFS execution, writable directories and SCR profile. DVB not opened."
    exit 0
fi
grep -qx board /var/run/axe-satip/mini && ! pidof minisatip >/dev/null ||
    { echo "Expected axe-satip board per-fe without minisatip" >&2; exit 1; }
for i in 0 1 2 3; do
    test -c /dev/dvb/adapter$i/frontend0 || exit 1
done
exec ./vdr "$@" -c "$profile" -v "$PWD/video" --cachedir="$PWD/cache-$id" \
    --resdir="$profile" -E "$PWD/cache-$id/epg.data" -p 6419 -l 3
