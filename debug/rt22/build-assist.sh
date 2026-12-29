#!/bin/sh
set -eu
cd "$(dirname "$0")"
lab=$PWD
[ "${1-}" = --image ] || exit 2
out=$(cd "${AXE_OUT:-../../out}" && pwd)
kernel=${KBUILD_DIR:?Set KBUILD_DIR to the prepared AXE kernel 22 build directory}
grep -qw axe_rt_sync_v1 "$kernel/Module.symvers"
export PATH="$out/sh-sh4--musl--stable-2025.08-1/bin:$PATH"
. ./csa-source.sh
work=$(mktemp -d "$out/assist.XXXXXX")
cp -r module *.h "$work/"
cp ../../packages/rt/ticket-abi.h "$work/"
cd "$work"
mkdir out rt-assist
cc -std=c99 -O2 -Wall -Werror "$lab/admission-test.c" -o admission-test
./admission-test
sh4-linux-gcc -DAXE_QUICK_TEST -DAXE_TICKS -DAXE_RING -c "$lab/mailbox.S" -o out/mailbox.o
compile() {
    sh4-linux-gcc -I"$src" -I"$src/src" -DNDEBUG -DHAVE_CONFIG_H -m4-nofpu \
        -O3 -funroll-loops -fno-tree-vectorize -ffreestanding -fno-pic -fno-pie \
        -fno-stack-protector -ffunction-sections -fdata-sections -c "$@"
}
compile -DAXE_WORD_IO -DAXE_BATCH -DAXE_TICKS -DAXE_RING -DAXE_FEED "$lab/csa-worker.c" -o feed.o
set --
for unit in dvbcsa_bs_algo dvbcsa_bs_block dvbcsa_bs_stream dvbcsa_bs_transpose_block dvbcsa_bs_transpose_stream32 dvbcsa_block; do
    compile "$src/src/$unit.c" -o "$unit.o"
    set -- "$@" "$unit.o"
done
sh4-linux-ld --gc-sections -T "$lab/worker.ld" out/mailbox.o feed.o "$@" -o feed.elf
sh4-linux-objcopy -j .text -O binary feed.elf rt-assist/axe-rt-batch.bin
awk '/^#define RT_SHA256 / {gsub(/"/,"",$3); print $3 "  rt-assist/axe-rt-batch.bin"}' module/word-expected.h | sha256sum -c -
flags="-DAXE_IDLE_TEST -DAXE_RESTART_TEST -DAXE_QUICK_TEST -DAXE_BATCH -DAXE_LONG_BATCH -DAXE_DEMAND -DAXE_RESIDENT -DAXE_ASYNC -DAXE_TICKS -DAXE_RING -DAXE_DIRECT_IN -DAXE_FEED -DAXE_ASSIST"
make -C "$kernel" ARCH=sh CROSS_COMPILE=sh4-linux- M="$work/module" KCFLAGS="$flags" modules
mkdir -p "$out/rt"
cp module/axe_rt.ko rt-assist/axe-rt-batch.bin "$out/rt/"
