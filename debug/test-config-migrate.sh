#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
preview=
cleanup() {
    if [ -n "$preview" ]; then
        rm -f "$preview"
        rmdir "${preview%/*}"
    fi
    rm -rf "$tmp"
}
trap cleanup EXIT
run() {
    sh rootfs/bin/axe-config-migrate "$tmp/input" rootfs/bin/axe-config.awk > "$tmp/report"
}
for version in 15 20 21; do
    case $version in
        15) cp rootfs/etc/config.default.15 "$tmp/input" ;;
        20) sed 's/^CFGVER="21"/CFGVER="20"/' rootfs/etc/config.default > "$tmp/input" ;;
        21) cp rootfs/etc/config.default "$tmp/input" ;;
    esac
    printf '%s\n' 'CUSTOMD="/etc/sysconfig/customd"' >> "$tmp/input"
    cp "$tmp/input" "$tmp/original"
    run
    preview=$(sed -n 's|^Preview: \(/tmp/axe-migrate\.[A-Za-z0-9]*/config\)$|\1|p' "$tmp/report")
    cmp "$tmp/input" "$tmp/original"
    expected=$version
    if [ "$version" = 15 ]; then expected=20; fi
    grep -qx "CFGVER=\"$expected\"" "$preview"
    grep -qx 'CUSTOMD="/etc/sysconfig/customd"' "$preview"
    grep -q '^CUSTOMD kept: requires BOOT_HOOKS=yes' "$tmp/report"
    grep -q '^SSH: key-only' "$tmp/report"
    if [ "$version" = 15 ]; then
        grep -q '^CROND: .*CRON_IMPORT=yes' "$tmp/report"
        grep -qx 'ETH_MTU="1500"' "$preview"
    else
        cmp "$preview" "$tmp/input"
    fi
    rm "$preview"
    rmdir "${preview%/*}"
    preview=
done
echo 'CFGVER="15"' >> "$tmp/input"
if run 2>"$tmp/error"; then exit 1; fi
grep -q 'duplicate CFGVER' "$tmp/error"
echo 'PASS migration previews, legacy warnings and duplicate rejection'
