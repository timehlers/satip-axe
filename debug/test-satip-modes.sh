#!/bin/sh
# Exercise the launcher check path with an isolated config and state directory.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/config" "$tmp/launcher"; rmdir "$tmp"' EXIT
export tmp
sed -e 's@^state=.*@state=$tmp@' -e 's@^cfg=.*@cfg=$tmp/config@' \
    -e 's@\. /etc/axe-lib/axe-unicable@. ./rootfs/bin/axe-unicable@' \
    rootfs/sbin/axe-satip > "$tmp/launcher"
check() {
    printf 'CFGVER="20"\nMINISATIP="yes"\nMINISATIP_OPTS="%s"\n' "$1" > "$tmp/config"
    sh "$tmp/launcher" check
}
unset AXE_TEST_JESS
base='Quad: -f -g -G -1 0 -e 0-3'
timing='-q *:30-108-30-30-30-500'
bands='0:0-975,1:1-1025,2:2-1075,3:3-1125'
legacy() {
    printf '%s\n' 'CFGVER="14"' "$@" > "$tmp/config"
    sh "$tmp/launcher" check
}
scr="$base -S 0:1,2-3:1 -u $bands $timing"
test "$(legacy 'MINISATIP5="yes"' "MINISATIP5_OPTS=\"-U 1 -u $bands\"")" = "$scr"
test "$(legacy 'MINISATIP="yes"' "MINISATIP_OPTS=\"-X 1 -u $bands\"")" = "$scr"
test "$(legacy 'MINISATIP7="yes"' "MINISATIP7_OPTS=\"-9 1,1,1,1 -u $bands -M 35\"")" = "$scr"
test "$(legacy 'MINISATIP8="yes"' "MINISATIP8_OPTS=\"--dmx-source 0-3:1 -u $bands\"")" = "$scr"
test "$(legacy 'MINISATIP="no"' 'MINISATIP_OPTS="-bad"' 'MINISATIP8="yes"' \
    'MINISATIP8_OPTS="-M *:1-2"')" = "$base -M *:1-2 $timing"
test "$(legacy 'MINISATIP8="yes"' 'MINISATIP8_OPTS="-bad"' 'MINISATIP5="yes"' \
    'MINISATIP5_OPTS="-D 4"')" = "$base -D 4 $timing"
test "$(legacy 'MINISATIP="yes"' 'MINISATIP_OPTS="-d 4"' 'MINISATIP5="yes"' \
    'MINISATIP5_OPTS="-bad"')" = "$base -D 4 $timing"
test "$(legacy 'MINISATIP8="no"' 'MINISATIP8_OPTS="-bad"')" = disabled
for bad in "-X 1 -u $bands" "-U 1 -u $bands" "-9 0,0,2,2 -u $bands" \
    "-9 1 -S 1-3:0 -u $bands" '-M 35' '-7 0:2,1:3' '-d 0:1-0'; do
    if legacy 'MINISATIP8="yes"' "MINISATIP8_OPTS=\"$bad\"" >/dev/null 2>&1; then exit 1; fi
done
if legacy 'MINISATIP7="yes"' 'MINISATIP7_OPTS=""' 'MINISATIP7_OPTS="-Q"' >/dev/null 2>&1; then exit 1; fi
if check "-X 1 -u $bands" >/dev/null 2>&1; then exit 1; fi
test "$(check '')" = "$base $timing"
override='2:30-108-30-30-30-15'
test "$(check "$timing -q $override")" = "$base $timing,$override"
test "$(check "$timing,$override")" = "$base $timing,$override"
test "$(check "-q $override $timing")" = "$base -q $override,${timing#-q }"
test "$(check '-H 5:50')" = "$base -H 5:50 $timing"
opts='-H 5:50 --satip-tcp -M 40 -b 50008:11550720 -q *:30-108-30-30-30-15'
test "$(check "$opts")" = "$base --satip-tcp -H 5:50 -b 50008:11550720 -q *:30-108-30-30-30-15"
test "$(check '-O')" = "$base --satip-tcp $timing"
map=0:0:0,0:1:0,1:2:0
test "$(check "-e 0-2 -A $map")" = "Quad: -f -g -G -1 0 -e 0-2 -A $map $timing"
test "$(check '-A 0:2:0,1:3:0 -e 2,3')" = "Quad: -f -g -G -1 0 -e 2,3 -A 0:2:0,1:3:0 $timing"
test "$(check '-e 0,2-3')" = "Quad: -f -g -G -1 0 -e 0,2-3 $timing"
for bad in "-A $map" "-e 0-1 -A $map" "-e 0-2 -A $map,1:0:0" \
    '-e 0 -A 64:0:0' '-e 0 -A 0:0:1' '-e 0 -A 0:0:0,' '-e 0-4' '-e 3-1' \
    '-e 0-2,2' '-e 1 -e 2' '-e 0 -A 0:0:0 -A 0:0:0' '-Q -e 0-2' "-e 0-2 -u $bands"; do
    if check "$bad" 2>/dev/null; then echo "Accepted $bad"; exit 1; fi
done
for mode in -u -j; do
    if check "$mode 0:0-975,1:1-975,2:2-1075,3:3-1125" 2>/dev/null; then exit 1; fi
    test "$(check "$mode $bands")" = "$base -S 1-3:0 $mode $bands $timing"
    test "$(check "$mode $bands --satip-tcp")" = "$base -S 1-3:0 --satip-tcp $mode $bands $timing"
    . ./rootfs/bin/axe-unicable
    for pair in 1=1-3:0 2=0:1,2-3:1 3=0-1:2,3:2 4=0-2:3; do
        input=${pair%=*}
        slaves=${pair#*=}
        expected="$base -S $slaves $mode $bands $timing"
        test "$(check "--scr-input $input $mode $bands")" = "$expected"
        test "$(check "$mode $bands -S $slaves")" = "$expected"
        MINISATIP_OPTS="$mode $bands --scr-input $input"
        read_quad_unicable
        slots=0,1,2,3
        if [ "$mode" = -j ]; then slots=jess:$slots; fi
        if [ "$input" != 1 ]; then slots=lnb$input:$slots; fi
        test "$quad_slots" = "$slots"
    done
done
if check '-j 0:0-975-17,1:1-975-23,2:2-1075,3:3-1125' 2>/dev/null; then exit 1; fi
test "$(check '-j 0:28-975-17,1:29-1025-23,2:30-1075,3:31-1125 --scr-input 4')" = 'Quad: JESS (PIN configured)'
for bad in '--scr-input 0' '--scr-input 5' '-S 0-3:1' '-S 0:1,2:3' '-S 1-3:0 --scr-input 1'; do
    if check "$bad -u $bands" 2>/dev/null; then exit 1; fi
done
for bad in '--scr-input 2' '-Q -S 1-3:0'; do
    if check "$bad" 2>/dev/null; then exit 1; fi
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
