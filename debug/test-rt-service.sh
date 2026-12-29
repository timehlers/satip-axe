#!/bin/sh
# Host simulation: no kernel modules, device nodes or real watchdog.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'if [ -f "$t/service" ]; then sh "$t/service" stop || :; fi; rm -rf "$t"' EXIT
mkdir -p "$t/var/run" "$t/tmp" "$t/etc" "$t/proc" "$t/sys/module/axe_flex_ro/parameters"
touch "$t/tmp/axe-profile-ready"
echo 'stopped ok' > "$t/tmp/axe-boot-wdt"
echo 'mtd:nand-data /mnt/data jffs2 ro,relatime' > "$t/proc/mounts"
echo 'erases=0 markers=0 errors=0' > "$t/sys/module/axe_flex_ro/parameters/data_stats"
sed -e "s|/var/run/|$t/var/run/|g;s|/proc/|$t/proc/|g;s|/sys/|$t/sys/|g" \
    -e "s|/usr/libexec/|$t/|g" \
    -e "s|/etc/axe|$t/etc/axe|g;s|/dev/console|$t/log|g;s|/mnt/axe-control|$t/control|g" \
    -e "s|/tmp/axe|$t/tmp/axe|g" \
    -e '/^case "\$#:/i . "$t/mock"' \
    -e 's/echo check > "\$check"/reset_check/;s/echo again > "\$check"/reset_check/' \
    rootfs/sbin/axe-rt > "$t/service"
export t
cat > "$t/mock" <<'EOF'
modprobe() { test "$1" = libsha256; }
insmod() {
    test "$*" = "/axe_rt.ko depth=0 predictive=0 submit_wake=1" || exit 1
    mkdir -p "$params"
    echo N > "$params/stopping"
    echo N > "$params/requested"
    echo N > "$params/batch_ready"
    echo 0 > "$params/batch_reads"
}
rmmod() { rm -rf "$params"; }
reset_check() {
    test "$(pwd -P)" = / || exit 1
    echo 'ready=1 result=PASS used=0' > "$check"
}
busybox() {
    test "$1 $2 $3" = "nice -n -10" || exit 1
    echo N > "$params/requested"
    echo Y > "$params/batch_ready"
    while ! grep -qx Y "$params/stopping" && [ ! -e "$t/idle" ]; do sleep 0.1; done
    echo N > "$params/batch_ready"
    echo 'ready=1 result=BENCH_OK used=1 safe=1' > "$check"
}
EOF
rt() { sh "$t/service" "$@"; }
cfg=$t/etc/axe-active.config
params=$t/sys/module/axe_rt/parameters
echo 'CFGVER="15"' > "$cfg"
cp "$cfg" "$t/original"
rt boot
cmp "$cfg" "$t/original"
rt start
rt status | grep -q waiting
echo Y > "$params/requested"
sleep 2
rt status | grep -q active
touch "$t/idle"
sleep 1
rt status | grep -q waiting
rm "$t/idle"
echo Y > "$params/requested"
sleep 2
rt status | grep -q active
rt stop
rt stop
rt status | grep -q stopped
cp rootfs/etc/config.default "$cfg"
sed -i 's/ro,/rw,/' "$t/proc/mounts"
rt boot
rt restart
cat > "$t/axe-nand" <<'EOF'
#!/bin/sh
set -eu
test ! -d "$t/sys/module/axe_rt/parameters"
if [ "$1" = write ]; then
    if [ "$3" = verified ]; then test -f ./verified || exit 1; fi
    sed -i 's/rw,/ro,/' "$t/proc/mounts"
    if [ "$3" = verified ]; then sed -i 's/ro,/rw,/' "$t/proc/mounts"; fi
    exit 0
fi
case "$2" in
    fw1) exit 0 ;;
    fw2) exit 2 ;;
    data) touch "$t/var/run/axe-nand-reboot" ;;
    *) exit 99 ;;
esac
EOF
chmod +x "$t/axe-nand"
rt maintenance axe-nand repair fw1
rt status | grep -q waiting
rc=0
rt maintenance axe-nand repair fw2 || rc=$?
test "$rc" = 2
rt status | grep -q waiting
rt maintenance axe-nand repair data
rt status | grep -q stopped
rm "$t/var/run/axe-nand-reboot"
rt maintenance axe-nand repair fw1
rt status | grep -q stopped
cp "$t/axe-nand" "$t/upgrade-fw"
rt start
mkdir "$t/stick"
touch "$t/stick/verified"
(cd "$t/stick" && rt maintenance upgrade-fw write fw2 verified)
rt status | grep -q waiting
rt maintenance upgrade-fw write fw2 unconfirmed
rt status | grep -q stopped
rt stop
sed -i 's/^AXE_RT="yes"/AXE_RT="no"/' "$cfg"
rt boot
test ! -d "$params"
echo 'AXE_RT="yes"' >> "$cfg"
if rt boot; then exit 1; fi
touch "$t/var/run/axe-nand-reboot"
if rt start; then exit 1; fi
echo 'PASS legacy default, idle, demand, rearm, stop, restart, opt-out and guards'
