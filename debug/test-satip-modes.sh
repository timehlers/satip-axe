#!/bin/sh
# Exercise the launcher check path with an isolated config and state directory.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/config" "$tmp/launcher"; rmdir "$tmp"' EXIT
export tmp
sed -e 's@^state=.*@state=$tmp@' -e 's@^cfg=.*@cfg=$tmp/config@' \
    -e 's@\. /bin/axe-unicable@. ./rootfs/bin/axe-unicable@' \
    rootfs/sbin/axe-satip > "$tmp/launcher"
check() {
    printf 'MINISATIP="yes"\nMINISATIP_OPTS="%s"\n' "$1" > "$tmp/config"
    sh "$tmp/launcher" check
}
unset AXE_TEST_JESS
base='Quad: -f -g -G -1 0 -e 0-3'
timing='-q *:30-108-30-30-30-500'
bands='0:0-975,1:1-1025,2:2-1075,3:3-1125'
test "$(check '')" = "$base $timing"
test "$(check '-H 5:50')" = "$base -H 5:50 $timing"
opts='-H 5:50 --satip-tcp -M 40 -b 50008:11550720 -q *:30-108-30-30-30-15'
test "$(check "$opts")" = "$base --satip-tcp -H 5:50 -b 50008:11550720 -q *:30-108-30-30-30-15"
test "$(check '-O')" = "$base --satip-tcp $timing"
for mode in -u -j; do
    test "$(check "$mode $bands")" = "$base -S 1-3:0 $mode $bands $timing"
    test "$(check "$mode $bands --satip-tcp")" = "$base -S 1-3:0 --satip-tcp $mode $bands $timing"
done
for flag in -Q --quattro; do
    test "$(check "$flag --satip-tcp")" = "$base --satip-tcp $timing"
    . ./rootfs/bin/axe-unicable
    MINISATIP_OPTS=$flag
    read_quad_unicable
    test "$quad_slots" = quattro
done
for bad in '-Q -Q' "-Q -u $bands" "-j $bands --quattro" '-u' '-j' "-u $bands -j $bands" '-u 0:0-975,1:0-1025,2:2-1075,3:3-1125'; do
    if check "$bad" 2>/dev/null; then exit 1; fi
done
echo 'PASS direct, quattro, SCR, JESS and invalid options'
