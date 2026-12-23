#!/bin/sh
# Run the installed boot scripts against disposable paths, never real MTD.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir -p "$t"/etc "$t"/bin "$t"/tmp "$t"/proc "$t"/mnt/data "$t"/params
cfg=$t/mnt/data/satip-axe/sysconfig
ln -s "$cfg" "$t/etc/sysconfig"
cp rootfs/etc/config.default "$t/etc/"
cp rootfs/bin/axe-config.awk "$t/bin/"
mkdir -p "$t/spool/crontabs"
for file in axe-config axe-firstboot axe-startup axe-ssh axe-cron; do
    sed -e 's|/etc/axe-lib/|/bin/|g' -e "s|/sys/module/axe_flex_ro/parameters|$t/params|g" \
        -e "s|/proc/mounts|$t/proc/mounts|g" \
        -e "s|/bin/axe-|$t/bin/axe-|g;s|/sbin/axe-data|true|g" \
        -e "s|/bin/dropbear |/bin/echo |g;s|/root/.ssh|$t/auth|g" \
        -e "s|/usr/sbin/crond |/bin/echo |g;s|/var/spool/cron/|$t/spool/|g" \
        -e "s|/etc/|$t/etc/|g;s|/mnt/|$t/mnt/|g" \
        -e "s| /tmp/axe-| $t/tmp/axe-|g;s|^hostname |: |" \
        -e "s|^export PATH=.*|export PATH=$t/bin:/usr/bin:/bin|" \
        -e "/stat -c %u/s| = 0 ]| = $(id -u) ]|" \
        rootfs/bin/"$file" > "$t/bin/$file"
    chmod +x "$t/bin/$file"
done
mkdir "$t/auth"
export PATH="$t/bin:/usr/bin:/bin"
printf '%s\n' '#!/bin/sh' 'case "$1" in -t) echo "$2" > "$4";; -y) test -s "$3";; esac' > "$t/bin/dropbearkey"
printf '%s\n' '#!/bin/sh' 'exit 0' > "$t/bin/sync"
chmod +x "$t/bin/dropbearkey" "$t/bin/sync"
boot() {
    rm -f "$t/tmp/axe-profile-ready" "$t/tmp/axe-config-source"
    "$t/bin/axe-config" usb-ready "$@"
}
mounts() { echo "$1 $t/mnt/data $2 $3,nosuid 0 0" > "$t/proc/mounts"; }
echo Y > "$t/params/data_rw"
echo 'reads=2 errors=0' > "$t/params/data_stats"
mounts mtd:nand-data jffs2 rw
boot recovery
test ! -e "$cfg"
mounts mtd:nand-data jffs2 ro
boot
test ! -e "$cfg"
mounts mtd:nand-data jffs2 rw
echo 'reads=2 errors=1' > "$t/params/data_stats"
boot
test ! -e "$cfg"
echo 'reads=2 errors=0' > "$t/params/data_stats"
boot
cmp "$cfg/config" rootfs/etc/config.default
awk 'NR==2 && $9=="time.google.com" {ok=1} END {exit !ok}' "$t/tmp/axe-settings"
grep -qx 'NAND 20' "$t/tmp/axe-config-source"
test "$(stat -c %a "$cfg/config")" = 600
for option in WATCHDOG_BOOT WATCHDOG_RUNTIME CRON_IMPORT; do
    grep -qx "$option=\"yes\"" "$t/etc/axe-active.config"
done
cron() { "$t/bin/axe-cron" | grep -q '^-S -c '; }
cron
test ! -s "$t/spool/crontabs/root"
echo '0 1 * * * true' > "$cfg/crontabs/root"
chmod 600 "$cfg/crontabs/root"
cron
cmp "$cfg/crontabs/root" "$t/spool/crontabs/root"
chmod 666 "$cfg/crontabs/root"
if cron; then exit 1; fi
rm "$cfg/crontabs/root"
if "$t/bin/axe-ssh"; then exit 1; fi
for type in ed25519 rsa; do
    key=$cfg/dropbear_${type}_host_key
    grep -qx "$type" "$key"
    test "$(stat -c %a "$key")" = 600
done
echo existing > "$cfg/authorized_keys"
echo different > "$t/etc/axe-first.pub"
rm "$cfg/config"
touch "$cfg/.axe-install.partial"
boot
grep -qx existing "$cfg/authorized_keys"
"$t/bin/axe-ssh" | grep -q '^-F -s '
cmp "$cfg/authorized_keys" "$t/auth/authorized_keys"
for pair in 'rsa ed25519' 'ed25519 rsa'; do
    set -- $pair
    echo preserved > "$cfg/dropbear_${1}_host_key"
    rm "$cfg/dropbear_${2}_host_key" "$t/etc/dropbear/dropbear_${2}_host_key"
    "$t/bin/axe-ssh" | grep -q '^-F -s .*dropbear_ed25519_host_key .*dropbear_rsa_host_key'
    grep -qx preserved "$cfg/dropbear_${1}_host_key"
    grep -qx "$2" "$cfg/dropbear_${2}_host_key"
done
cp rootfs/etc/config.default.15 "$cfg/config"
boot
cmp rootfs/etc/config.default.15 "$cfg/config"
grep -qx 'NAND 15' "$t/tmp/axe-config-source"
for ver in legacy 1 7 8 9 10 11 12 13 14; do
    {
        if [ "$ver" != legacy ]; then echo "CFGVER=\"$ver\""; fi
        case "$ver" in legacy|1|7) ;; *) echo 'HOSTNAME="satip-axe"' ;; esac
        printf '%s\n' 'IPV4="192.168.3.8"' 'IPV4_NETMASK="255.255.255.0"' \
            'DROPBEAR="yes"' 'MINISATIP8="yes"' 'MINISATIP8_OPTS="-Q"' \
            'NFSD="yes"' 'NFSD_HOTPLUG_EXPORT="*"'
    } > "$cfg/config"
    boot
    cmp "$cfg/config" "$t/etc/axe-active.config"
    grep -qx "NAND $ver" "$t/tmp/axe-config-source"
    grep -q '^192.168.3.8 255.255.255.0 ' "$t/tmp/axe-settings"
    if awk -f rootfs/bin/axe-nfsd.awk "$cfg/config"; then exit 1; fi
done
for ver in 0 16 21 99; do
    sed "s/^CFGVER=.*/CFGVER=\"$ver\"/" rootfs/etc/config.default > "$cfg/config"
    boot
    test ! -e "$t/tmp/axe-profile-ready"
done
: > "$cfg/config"
boot
test ! -s "$cfg/config"
test ! -e "$t/tmp/axe-profile-ready"
rm "$cfg/config"
ln -s "$t/absent" "$cfg/config"
boot
test -L "$cfg/config"
test ! -e "$t/absent"
rm "$cfg/config" "$cfg/authorized_keys"
touch "$t/etc/axe-usb-test" "$t/etc/axe-firstboot-ram"
printf '%s\n' '#!/bin/sh' 'exit 0' > "$t/bin/mount"
chmod +x "$t/bin/mount"
mounts tmpfs tmpfs rw
boot
grep -qx 'RAM 20' "$t/tmp/axe-config-source"
cron
cmp "$t/etc/axe-first.pub" "$cfg/authorized_keys"
echo 'PASS first boot, recovery, storage guards, config preservation and key handling'
