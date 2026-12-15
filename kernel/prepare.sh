#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
archive=${LINUX_ARCHIVE:-out/linux-6.12.121.tar.xz}
src=out/linux-6.12.121-axe
hash=7b2d2012e6ec4014dd5c4762100e110bc48ee03852ca687afde8a21e85d62608
mkdir -p out
if [ ! -f "$archive" ] && [ -z "${LINUX_ARCHIVE:-}" ]; then
    curl -fL https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.121.tar.xz -o "$archive.part"
    echo "$hash  $archive.part" | sha256sum -c -
    mv "$archive.part" "$archive"
fi
echo "$hash  $archive" | sha256sum -c -
mkdir "$src"
tar -xJf "$archive" -C "$src" --strip-components=1
while IFS= read -r name; do
    echo "Applying $name"
    patch --batch --forward --fuzz=0 -s -d "$src" -p1 < "kernel/patches/$name"
done < kernel/series
cp kernel/idl4k_defconfig "$src/arch/sh/configs/"
cp kernel/drivers/*.c kernel/drivers/*.h "$src/drivers/media/dvb-frontends/"
touch "$src/.axe-prepared"
