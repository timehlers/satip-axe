#!/bin/sh
set -eu
root=$PWD
dl=$root/out/downloads
dest=$root/out/userspace
package=$1
csa=$root/out/pkg/libdvbcsa
case "$package" in
    rt-libdvbcsa|rt-minisatip)
        package=${package#rt-}
        dest=$root/out/rt-userspace
        csa=$root/out/pkg/rt-libdvbcsa ;;
esac
mkdir -p "$dl" "$dest/bin" "$dest/sbin" "$dest/usr/sbin" "$dest/usr/bin" "$dest/usr/libexec" out/pkg
jobs=${JOBS:-4}
work=$(mktemp -d "$root/out/pkg/$1.XXXXXX")
cd "$work"
unset ARCH CROSS_COMPILE MAKEFLAGS
require_network() {
    [ "${OFFLINE:-0}" != 1 ] || { echo "Offline: missing $1" >&2; exit 1; }
}
unpack() {
    line=$(grep -F "/$1" "$root/packages/sources")
    hash=${line%% *}
    url=${line#* }
    file=$dl/$1
    if [ ! -f "$file" ]; then
        require_network "$file"
        curl -fL --retry 3 "$url" -o "$file.part"
        echo "$hash  $file.part" | sha256sum -c -
        mv "$file.part" "$file"
    fi
    echo "$hash  $file" | sha256sum -c -
    tar -xf "$file"
}
checkout() {
    repo=$dl/$1
    if [ ! -d "$repo" ]; then
        require_network "$repo"
        git clone --no-checkout "$2" "$repo"
    fi
    if ! git -C "$repo" cat-file -e "$3^{commit}"; then
        require_network "$repo commit $3"
        git -C "$repo" fetch origin "$3"
    fi
    git clone --no-checkout "$repo" "$1"
    git -C "$1" checkout --detach "$3"
}
. "$root/packages/$package.sh"
