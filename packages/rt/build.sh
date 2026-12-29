# Sourced after installing the MR18 archive. No kernel module is required.
rt=$root/packages/rt
archive=$csa/lib/libdvbcsa.a
mkdir -p "$csa/include/dvbcsa"
cp "$rt/dvbcsa_queue.h" "$csa/include/dvbcsa/"
grep -qx '#define DVBCSA_USE_UINT32 1' config.h
sh4-linux-objcopy --redefine-sym dvbcsa_bs_decrypt=axe_host_decrypt "$archive"
sh4-linux-gcc -O3 -funroll-loops -fno-tree-vectorize -Wall -Werror \
    -DHAVE_CONFIG_H -I. -Isrc -c "$rt/lib-route.c" -o "$work/route.o"
sh4-linux-ar rcs "$archive" "$work/route.o"
if [ "$1" != rt-libdvbcsa ]; then
    return 0
fi
sh4-linux-gcc -O2 -DHAVE_CONFIG_H -I. -Isrc -static "$rt/batch-test.c" \
    "$archive" -pthread -o "$work/check"
mkdir -p "$csa/bin"
cp "$work/check" "$csa/bin/rt-check"
sh4-linux-gcc -O2 -Wall -Werror -DHAVE_CONFIG_H -I. -Isrc -static "$rt/queue-test.c" \
    "$archive" -pthread -o "$csa/bin/queue-check"
