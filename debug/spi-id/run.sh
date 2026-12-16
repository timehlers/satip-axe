#!/bin/sh
set -eu
umask 077
case "$*" in
    '') passes=0 ;;
    --backup) passes='1 2' ;;
    *) echo "Usage: $0 [--backup]" >&2; exit 2 ;;
esac
cd "$(dirname "$0")"
sha256sum -c SHA256SUMS
if test "$passes" != 0; then
    out=$(mktemp -d "$HOME/axe-spi.XXXXXX")
    echo "Private directory: $out"
fi
box() {
    ssh -T -o BatchMode=yes -o ConnectTimeout=5 root@192.168.1.3 "$@"
}
capture() {
dir=$(box 'mktemp -d /tmp/spi-id.XXXXXX')
echo "$dir" | grep -Eq '^/tmp/spi-id\.[a-zA-Z0-9]{6}$'
tar cf - axe_spi_id.ko SHA256SUMS | box "cd $dir && tar xf -"
box "cd $dir && sh -s $1" <<'REMOTE'
set -eu
cleanup() {
    rm -f axe_spi_id.ko SHA256SUMS
    rmdir "$PWD"
}
trap cleanup EXIT
sha256sum -c SHA256SUMS >&2
test "$(uname -r)" = 6.12.122-axe-idl4k_7108
test "$(cat /etc/axe-usb-test)" = 119
grep -Eq '^cpu type[[:space:]]*: STi7108' /proc/cpuinfo
echo "Checking idle tuners on Stage 119" >&2
if ! grep -q ' commanded=0 lock=0 ' /proc/axe_sec; then
    echo "Tuners not confirmed idle; SPI probe skipped." >&2
    cat /proc/axe_sec >&2
    exit 1
fi
test ! -d /sys/module/axe_spi_id
insmod ./axe_spi_id.ko pass="$1"
trap 'rmmod axe_spi_id; cleanup' EXIT
result=$(cat /sys/module/axe_spi_id/parameters/result)
echo "$result" >&2
echo "$result" | grep -q ' rc=0 '
if test "$1" != 0; then
    test "$(cat /sys/module/axe_spi_id/parameters/pass)" = "$1"
    cat /proc/axe_spi_snapshot
fi
REMOTE
}
if test "$passes" = 0; then
    capture 0
    exit 0
fi
for pass in $passes; do
    file="$out/pass$pass.partial"
    capture "$pass" > "$file"
    test "$(wc -c < "$file")" -eq 2097152 || { echo "Wrong size: $file" >&2; exit 1; }
    sha256sum "$file"
done
cd "$out"
cmp pass1.partial pass2.partial
mv pass1.partial spi-2MiB.bin
mv pass2.partial spi-repeat.bin
sha256sum spi-2MiB.bin spi-repeat.bin > SHA256SUMS
sha256sum -c SHA256SUMS
echo "PASS two identical SPI reads: $out"
if command -v strings >/dev/null; then
    LC_ALL=C strings -t x spi-2MiB.bin | awk '/U-Boot [0-9]/ {print "U-Boot string at 0x" $1}'
fi
