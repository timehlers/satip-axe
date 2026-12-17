#!/bin/sh
set -eu
sdk=$1
hash=cd08c2335b4676c3f51a8dd3b1b43cb02a8148b5c118b9c439f481ddb51bacf6
dest=$PWD/out/$sdk
archive=out/downloads/$sdk.tar.xz
if [ -x "$dest/bin/sh4-linux-gcc" ] && [ -x "$dest/bin/sh4-linux-g++" ] &&
   [ "$(cat "$dest/.axe-ready" 2>/dev/null)" = "$hash" ]; then
    echo "Using $dest"
    exit 0
fi
[ ! -e "$dest" ] || { echo "Incomplete SDK: move $dest aside first" >&2; exit 1; }
mkdir -p out/downloads
work=$(mktemp -d out/.toolchain.XXXXXX)
trap 'rm -rf "$work"' EXIT
if [ ! -f "$archive" ]; then
    [ "${OFFLINE:-0}" != 1 ] || { echo "Offline: missing $archive" >&2; exit 1; }
    curl -fL --retry 3 "https://toolchains.bootlin.com/downloads/releases/toolchains/sh-sh4/tarballs/$sdk.tar.xz" -o "$work/archive"
    echo "$hash  $work/archive" | sha256sum -c -
    mv "$work/archive" "$archive"
else
    echo "$hash  $archive" | sha256sum -c -
fi
tar -xJf "$archive" -C "$work"
sh "$work/$sdk/relocate-sdk.sh" "$dest"
"$work/$sdk/bin/sh4-linux-gcc" --version
"$work/$sdk/bin/sh4-linux-g++" --version
echo "$hash" > "$work/$sdk/.axe-ready"
mv -T "$work/$sdk" "$dest"
