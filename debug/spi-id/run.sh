#!/bin/sh
set -eu
cd "$(dirname "$0")"
sha256sum -c SHA256SUMS
box() {
    ssh -T -o BatchMode=yes -o ConnectTimeout=5 root@192.168.1.3 "$@"
}
dir=$(box 'mktemp -d /tmp/spi-id.XXXXXX')
echo "$dir" | grep -Eq '^/tmp/spi-id\.[a-zA-Z0-9]{6}$'
tar cf - axe_spi_id.ko SHA256SUMS | box "cd $dir && tar xf -"
box "cd $dir && sh -s" <<'REMOTE'
set -eu
cleanup() {
    rm -f axe_spi_id.ko SHA256SUMS
    rmdir "$PWD"
}
trap cleanup EXIT
sha256sum -c SHA256SUMS
test "$(uname -r)" = 6.12.122-axe-idl4k_7108
test "$(cat /etc/axe-usb-test)" = 119
grep -Eq '^cpu type[[:space:]]*: STi7108' /proc/cpuinfo
echo "Checking idle tuners on Stage 119"
if ! grep -q ' commanded=0 lock=0 ' /proc/axe_sec; then
    echo "Tuners not confirmed idle; SPI probe skipped." >&2
    cat /proc/axe_sec >&2
    exit 1
fi
test ! -d /sys/module/axe_spi_id
insmod ./axe_spi_id.ko
trap 'rmmod axe_spi_id; cleanup' EXIT
result=$(cat /sys/module/axe_spi_id/parameters/result)
echo "$result"
echo "$result" | grep -q ' rc=0 '
REMOTE
