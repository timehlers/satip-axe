#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
archive=${LINUX_ARCHIVE:-out/downloads/linux-6.12.122.tar.xz}
src=out/linux-6.12.122-axe
hash=9996dbb27157f37ead16b49d64fef540a5a49e87165aeb129dd088d1dfc18f3a
mkdir -p out/downloads
if [ -z "${LINUX_ARCHIVE:-}" ] && [ ! -f "$archive" ] && [ -f out/linux-6.12.122.tar.xz ]; then
    archive=out/linux-6.12.122.tar.xz
fi
if [ ! -f "$archive" ] && [ -z "${LINUX_ARCHIVE:-}" ]; then
    [ "${OFFLINE:-0}" != 1 ] || { echo "Offline: missing $archive" >&2; exit 1; }
    curl -fL https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.122.tar.xz -o "$archive.part"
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
