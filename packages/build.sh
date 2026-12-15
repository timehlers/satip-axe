#!/bin/sh
set -eu
root=$PWD
dl=$root/out/downloads
dest=$root/out/userspace
mkdir -p "$dl" "$dest/bin" "$dest/sbin" "$dest/usr/sbin" "$dest/usr/bin" "$dest/usr/libexec" out/pkg
jobs=${JOBS:-4}
work=$(mktemp -d "$root/out/pkg/$1.XXXXXX")
cd "$work"
unset ARCH CROSS_COMPILE MAKEFLAGS
unpack() {
    line=$(grep -F "/$1" "$root/packages/sources")
    hash=${line%% *}
    url=${line#* }
    file=$dl/$1
    if [ ! -f "$file" ]; then
        curl -fL --retry 3 "$url" -o "$file.part"
        echo "$hash  $file.part" | sha256sum -c -
        mv "$file.part" "$file"
    fi
    echo "$hash  $file" | sha256sum -c -
    tar -xf "$file"
}
. "$root/packages/$1.sh"
