#!/bin/sh
# Run from tim-host with the Stage 117 test bundle. No flash writes.
set -eu
cd "$(dirname "$0")"
check=${1:-/tmp/axe-ts-check}
test -x "$check"
command -v perl >/dev/null
test "$(df -Pk "${TMPDIR:-/tmp}" | awk 'END {print $4}')" -ge 4194304
sha256sum -c SHA256SUMS
box() {
    ssh -T -o BatchMode=yes -o ConnectTimeout=5 root@192.168.1.3 "$@"
}
work=$(box 'mktemp -d /tmp/quad64.XXXXXX')
echo "$work" | grep -Eq '^/tmp/quad64\.[a-zA-Z0-9]{6}$'
tar cf - idl4k-nim.ko quad-pid64 | box "cd $work && tar xf -"
box "cd $work && sh -s $(sha256sum idl4k-nim.ko | cut -d' ' -f1) $(sha256sum quad-pid64 | cut -d' ' -f1)" <<'REMOTE'
set -eu
echo "$1  idl4k-nim.ko" | sha256sum -c -
echo "$2  quad-pid64" | sha256sum -c -
chmod 700 quad-pid64
test "$(cat /etc/axe-usb-test)" = 117
test "$(uname -r)" = 6.12.122-axe-idl4k_7108
test "$(ulimit -n)" -ge 280
pidof minisatip >/dev/null
grep -q '^enabled=1 slots=0,1,2,3 volts=0 .* commanded=0 lock=0 rc=0$' /proc/axe_sec
grep -q '^1 0 0 ' /proc/axe_live
tr '\000' '\n' < "/proc/$(pidof minisatip)/cmdline" |
    grep -Fxq '0:0-1210,1:1-1420,2:2-1680,3:3-2040'
recover() {
    echo "Test failed; attempting to restore image driver" >&2
    echo off > /proc/axe_sec || :
    echo 0 > /proc/axe_live || :
    axe-dvb reload && axe-satip live || echo "Check axe-status manually" >&2
}
axe-satip stop
trap recover EXIT
axe-dvb try-nim "$PWD/idl4k-nim.ko" "$1"
test "$(cat /sys/module/idl4k_nim/version)" = 117-pid64-21504
echo 0,1,2,3 > /proc/axe_sec
echo 1 > /proc/axe_live
./quad-pid64 --axe-quad-0-1-2-3
cat /proc/axe_live
grep -q '^1 0 0 256 256 ' /proc/axe_live
echo off > /proc/axe_sec
echo 0 > /proc/axe_live
grep -q '^0 0 0 ' /proc/axe_live
echo "PASS 4 x 64 filters"
axe-satip live
trap - EXIT
REMOTE
sh ./axe-quad-cycles.sh ./axe-quad-satip-retune.sh "$check" --running
box 'axe-status; logread | grep -F "minisatip[$(pidof minisatip)]" | tail -15'
