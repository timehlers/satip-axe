#!/bin/sh
# RC19 only. Reuse the exact Jalle19 test binary on isolated NFSv3 mounts.
set -eu
bench=/mnt/mnt/axe-nfs-legacy
vm=/proc/sys/vm
queue=$(cat /sys/class/net/eth0/tx_queue_len)
old=$(cat "$vm/dirty_ratio")
echo "txqueuelen=$queue dirty_ratio=$old"
if [ "$queue" != 2000 ] || [ "$old" != 20 ] || [ "$(cat "$vm/dirty_bytes")" != 0 ]; then
    echo 'Unexpected baseline; no changes made.' >&2
    exit 1
fi
if [ ! -x "$bench" ] || pidof vdr >/dev/null; then
    echo 'Requires executable /mnt/mnt/axe-nfs-legacy and VDR stopped.' >&2
    exit 1
fi
src=$(awk '$2=="/mnt/mnt" && $3=="nfs" && $4 ~ /(^|,)vers=3(,|$)/ {print $1}' /proc/mounts)
test -n "$src" || { echo 'Missing NFSv3 mount'; exit 1; }
uname -a
ethtool -k eth0 | grep -E '^(scatter-gather|generic-|tcp-segmentation|[rt]x-checksumming)'
dir=$(mktemp -d /tmp/axe-matrix.XXXXXX)
work=
restore() {
    if [ "$(cat "$vm/dirty_ratio")" != "$old" ]; then
        echo "$old" > "$vm/dirty_ratio" && [ "$(cat "$vm/dirty_ratio")" = "$old" ]
    fi
}
cleanup() {
    trap '' INT TERM HUP
    restore || { echo "Restore dirty_ratio=$old manually!" >&2; exit 1; }
    echo "Restored dirty_ratio=$old"
    if [ -n "$work" ]; then
        rm -f "$work"/.axe-write-??????
        rmdir "$work"
    fi
    if grep -q " $dir " /proc/mounts; then umount "$dir"; fi
    rmdir "$dir"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP
for locking in lock nolock; do
    /sbin/mount.nfs "$src" "$dir" -o "vers=3,proto=tcp,$locking,nosuid,nodev,noexec,nosharecache,retry=0,wsize=1048576"
    grep " $dir " /proc/mounts
    awk -v d="$dir" -v mode="$locking" '$2==d && $3=="nfs" {
        opts="," $4 ","
        locked=index(opts,",local_lock=none,")
        unlocked=index(opts,",nolock,") || index(opts,",local_lock=all,")
        ok=index(opts,",wsize=1048576,") && (mode=="lock" ? locked && !unlocked : unlocked)
    } END { exit !ok }' /proc/mounts
    work=$(mktemp -d "$dir/axe-vdr-2.8.4/video/.axe-bench-XXXXXX")
    ratios="20 40"
    if [ "$locking" = nolock ]; then ratios="40 20"; fi
    for ratio in $ratios; do
        echo "$ratio" > "$vm/dirty_ratio"
        test "$(cat "$vm/dirty_ratio")" = "$ratio"
        echo "=== $locking dirty_ratio=$ratio ==="
        "$bench" "$work"
    done
    restore
    rmdir "$work"
    work=
    umount "$dir"
done
