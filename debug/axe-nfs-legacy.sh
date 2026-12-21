#!/bin/sh
set -eu
cd /mnt/mnt/axe-vdr-2.8.4/video
grep -q ' /mnt/mnt nfs ' /proc/mounts || exit 1
dir=$(mktemp -d .axe-bench-XXXXXX)
cleanup() {
    rm -f "$dir"/.axe-write-??????
    rmdir "$dir"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP
/mnt/mnt/axe-nfs-legacy "$dir"
