#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
umask 077
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cfg=$t/mnt/data/satip-axe/sysconfig
tab=$t/var/spool/cron/crontabs/root
mkdir -p "$cfg/crontabs" "$t/etc" "$t/tmp" "$(dirname "$tab")"
ln -s "$cfg" "$t/etc/sysconfig"
touch "$t/tmp/axe-profile-ready"
echo 'NAND 15' > "$t/tmp/axe-config-source"
echo "mtd:nand-data $t/mnt/data jffs2 ro,nosuid,nodev,noexec 0 0" > "$t/mounts"
for f in axe-startup axe-hook axe-cron axe-config.awk; do
    sed -e "s|/tmp/axe-|$t/tmp/axe-|g;s|/mnt/data|$t/mnt/data|g;s|/etc/|$t/etc/|g" \
        -e "s|/proc/mounts|$t/mounts|g;s|$t/etc/axe-lib/axe-startup|$t/axe-startup|g" \
        -e "s|/var/spool|$t/var/spool|g;s|/usr/sbin/crond|/bin/true|" \
        -e "/stat -c %u/s/ = 0 / = $(id -u) /" \
        "rootfs/bin/$f" > "$t/$f"
done
snapshot() {
    cp "$cfg/config" "$t/etc/axe-active.config"
    awk -f "$t/axe-config.awk" "$cfg/config" > "$t/tmp/axe-settings"
}
reject() {
    if sh "$@" 2>/dev/null; then echo "Unexpected success: $*" >&2; exit 1; fi
}
for f in early-customd customd localboot; do
    echo "echo $f >> $t/log" > "$cfg/$f"
done
chmod 700 "$cfg/localboot"
echo '* * * * * true' > "$cfg/crontabs/root"
cp rootfs/etc/config.default.15 "$cfg/config"
snapshot
sh "$t/axe-hook" late
sh "$t/axe-cron"
test ! -e "$t/log"
test ! -s "$tab"
printf '%s\n' 'BOOT_HOOKS="yes" # enabled' 'CRON_IMPORT="yes"' >> "$cfg/config"
snapshot
sh "$t/axe-hook" late
grep -qx localboot "$t/log"
sh "$t/axe-cron"
cmp "$tab" "$cfg/crontabs/root"
echo '# RAM only' >> "$tab"
test "$(wc -l < "$cfg/crontabs/root")" = 1
echo "EARLY_CUSTOMD=\"$t/etc/sysconfig/early-customd\"" >> "$cfg/config"
echo "CUSTOMD=\"$t/etc/sysconfig/customd\"" >> "$cfg/config"
snapshot
sh "$t/axe-hook" early
sh "$t/axe-hook" late
printf '%s\n' localboot early-customd customd > "$t/expected"
cmp "$t/expected" "$t/log"
chmod 666 "$cfg/customd"
reject "$t/axe-hook" late
chmod 600 "$cfg/customd"
mv "$cfg/crontabs/root" "$cfg/jobs"
ln -s ../jobs "$cfg/crontabs/root"
reject "$t/axe-cron"
echo '# changed' >> "$cfg/config"
reject "$t/axe-hook" late
echo 'BOOT_HOOKS="yes"' >> "$cfg/config"
snapshot
sh "$t/axe-hook" late
cmp "$t/expected" "$t/log"
echo 'PASS opt-in startup, fallback, snapshot and trust checks'
