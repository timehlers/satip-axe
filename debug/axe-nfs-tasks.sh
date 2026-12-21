#!/bin/sh
set -eu
cd /mnt/mnt/axe-vdr-2.8.4/video
grep -q ' /mnt/mnt nfs ' /proc/mounts || exit 1
uname -r
grep ' /mnt/mnt nfs ' /proc/mounts
dir=$(mktemp -d .axe-bench-XXXXXX)
cleanup() {
    rm -f "$dir"/.axe-write-??????
    rmdir "$dir"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP
for i in 1 2 3; do
    echo "NFS CPU comparison $i/3 (no perf)"
    /mnt/mnt/axe-nfs-tasks2 "$dir" /proc/[0-9]*/stat
done
