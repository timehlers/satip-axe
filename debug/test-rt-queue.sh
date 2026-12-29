#!/bin/sh
# Native tests with the configured UINT32 sources; no board access.
set -eu
cd "$(dirname "$0")/.."
root=$PWD
if [ -z "${CSA_SRC:-}" ]; then
    test -s out/pkg/libdvbcsa.source || {
        echo "Build libdvbcsa first or set CSA_SRC" >&2
        exit 1
    }
    CSA_SRC=$(cat out/pkg/libdvbcsa.source)
fi
cd "$CSA_SRC"
grep -qx '#define DVBCSA_USE_UINT32 1' config.h
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cp "$root/debug/rt22/test-copy-group.c" "$t/"
cc -O2 -Wall -Werror -I"$root/packages/rt" "$t/test-copy-group.c" -o "$t/copy"
"$t/copy"
set -- -O1 -g -Wall -Werror -pthread -DMOCK -DHAVE_CONFIG_H -I. -Isrc
if [ "${SANITIZE:-0}" = 1 ]; then
    set -- "$@" -fsanitize=address,undefined -no-pie -fno-sanitize-recover=all
fi
cc "$@" -Ddvbcsa_bs_decrypt=axe_host_decrypt -c src/dvbcsa_bs_algo.c -o "$t/host.o"
for test in batch queue; do
    cc "$@" "$root/packages/rt/$test-test.c" "$t/host.o" \
        src/dvbcsa_bs_key.c src/dvbcsa_bs_stream.c src/dvbcsa_bs_block.c \
        src/dvbcsa_bs_transpose_block.c src/dvbcsa_bs_transpose_stream32.c \
        src/dvbcsa_key.c src/dvbcsa_block.c -o "$t/$test"
    "$t/$test"
done
