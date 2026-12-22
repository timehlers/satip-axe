#!/bin/sh
# Run from the checkout used to build the running USB image.
set -eu
src=$(CDPATH= cd "$(dirname "$0")" && pwd)
build=$PWD/out/build
version=$(python3 -B tools/axe_version.py)
test -s "$build/Module.symvers" && test -s "$build/include/config/kernel.release" ||
    { echo "Run from the matching checkout after make dist." >&2; exit 1; }
export PATH="$PWD/out/sh-sh4--musl--stable-2025.08-1/bin:$PATH"
dest=$(mktemp -d "$PWD/out/spi-reader.XXXXXX")
cp "$src"/Kbuild "$src"/axe_spi_id.c "$src"/run.sh "$src"/boot-env.py "$dest/"
printf '%s\n' "$version" > "$dest/VERSION"
cp "$build/include/config/kernel.release" "$dest/"
make -C "$build" ARCH=sh CROSS_COMPILE="${CROSS_COMPILE:-sh4-linux-}" M="$dest" modules
cd "$dest"
sha256sum axe_spi_id.ko VERSION kernel.release > SHA256SUMS
echo "AXE_HOST=RECEIVER sh '$dest/run.sh' --boot-env"
