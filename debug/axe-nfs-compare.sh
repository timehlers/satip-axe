#!/bin/sh
# Run from the NFS export root on an idle receiver.
set -eu
case ${1:-baseline} in
    baseline|wsize|dirty) mode=${1:-baseline} ;;
    *) echo 'Usage: sh axe-nfs-compare.sh [baseline|wsize|dirty]' >&2; exit 2 ;;
esac
cd /mnt/mnt
bench=/mnt/mnt/axe-nfs-write
video=axe-vdr-2.8.4/video
test -x "$bench" || { echo "Missing executable: $bench"; exit 1; }
if pidof vdr >/dev/null; then echo 'Stop VDR first.'; exit 1; fi
src=$(awk '$2=="/mnt/mnt" && $3=="nfs" && $4 ~ /(^|,)vers=3(,|$)/ {print $1}' /proc/mounts)
test -n "$src" || { echo 'Expected NFSv3 at /mnt/mnt'; exit 1; }
uname -a
grep ' /mnt/mnt ' /proc/mounts
ethtool -k eth0 2>/dev/null | grep -E '^(scatter-gather|generic-|tcp-segmentation|[rt]x-checksumming)' || :
vm=/proc/sys/vm
for key in dirty_ratio dirty_background_ratio dirty_bytes dirty_background_bytes dirty_writeback_centisecs dirty_expire_centisecs; do
    if [ -r "$vm/$key" ]; then echo "$key=$(cat "$vm/$key")"; fi
done
if [ "$mode" = baseline ]; then exec "$bench"; fi
dir=
restore=no
cleanup() {
    trap '' INT TERM HUP
    if [ "$restore" = yes ]; then
        echo "$old" > "$vm/dirty_writeback_centisecs" || exit 1
        echo "Restored dirty_writeback_centisecs=$(cat "$vm/dirty_writeback_centisecs")"
    fi
    if [ -n "$dir" ]; then
        if grep -q " $dir " /proc/mounts; then umount "$dir" || exit 1; fi
        rmdir "$dir"
    fi
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP
if [ "$mode" = dirty ]; then
    old=$(cat "$vm/dirty_writeback_centisecs")
    test "$old" != 100 || { echo 'Already at 100; skipped'; exit 0; }
    restore=yes
    echo 100 > "$vm/dirty_writeback_centisecs"
    echo 'Temporary dirty_writeback_centisecs=100'
    "$bench" "$video"
else
    dir=$(mktemp -d /tmp/axe-nfs.XXXXXX)
    # Separate cache so the running mount cannot silently override wsize.
    # Only the benchmark's new, private files are accessed via this mount.
    for size in 262144 65536; do
        /sbin/mount.nfs "$src" "$dir" -o "vers=3,proto=tcp,lock,nosuid,nodev,noexec,nosharecache,retry=0,wsize=$size"
        grep " $dir " /proc/mounts
        awk -v d="$dir" -v s="$size" '$2==d && $3=="nfs" && index("," $4 ",", ",wsize=" s ","){ok=1} END{exit !ok}' /proc/mounts
        "$bench" "$dir/$video"
        umount "$dir"
    done
fi
