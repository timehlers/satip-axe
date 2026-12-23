#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT
mkdir -p "$dir"/run "$dir"/block "$dir"/stick
touch "$dir/block/sda1" "$dir/stick/idl4k.scr" "$dir/axe-profile-ready"
echo test.fw > "$dir/image"
echo '1.2 network-start' > "$dir/run/axe-boot-phases"
echo 'NAND 14' > "$dir/axe-config-source"
printf 'SECRET\ndhcp - -\n' > "$dir/axe-settings"
sed -e "s|/etc/axe-diag-image|$dir/image|g; s|/var/run|$dir/run|g" \
    -e "s|/sys/class/block|$dir/block|g; s|/sys/class/net|$dir/net|g" \
    -e "s|/tmp/axe-|$dir/axe-|g; s|/proc/mounts|$dir/mounts|g" \
    -e 's|/bin/axe-media|true|; s|^        if \[ -n "\$stick"|        stick=\${stick:+$dir/stick}\n&|' \
    rootfs/bin/axe-boot-diag > "$dir/test"
readlink() { echo /platform/ehci-platform.0/usb1/sda1; }
sleep() { :; }
fsync() { test -e "$1"; }
dmesg() { echo 'sn=SECRET AXE GMAC1 PHY1 id=001cc915 attempt=3 uuid=SECRET'; }
ip() { echo 'inet 192.0.2.1'; }
pidof() { test "$1" = udhcpc; }
run() ( . "$dir/test" )
echo '/dev/sda1 /media/TEST vfat rw,nosuid 0 0' > "$dir/mounts"
run
touch "$dir/stick/test.fw"
echo '/dev/sda1 /media/TEST vfat ro,nosuid 0 0' > "$dir/mounts"
run
test -z "$(find "$dir/stick" -name 'AXE-BOOT-*')"
echo '/dev/sda1 /media/TEST vfat rw,nosuid 0 0' > "$dir/mounts"
run
run
set -- "$dir"/stick/AXE-BOOT-*
test "$#" = 2
for log do
    test "$(grep -c '^uptime=' "$log")" = 7
    grep -q 'attempt=3' "$log"
    grep -q 'mode=dhcp' "$log"
    grep -q 'ipv4=yes' "$log"
    if grep -Eq 'SECRET|192\.0\.2' "$log"; then exit 1; fi
done
echo 'PASS offline USB diagnostics'
