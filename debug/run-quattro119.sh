#!/bin/sh
# Host-side RAM experiment on the matrix1 USB test system.
set -eu
cd "$(dirname "$0")"
host=${1:?usage: sh run-quattro119.sh HOST}
remote() { ssh -oBatchMode=yes -oConnectTimeout=6 "root@$host" "$@"; }
sha256sum -c SHA256SUMS
python3 axe-direct-quad.py --help >/dev/null
remote 'set -e
    test "$(cat /etc/axe-usb-test)" = 119
    test "$(cat /sys/module/idl4k_nim/version)" = 119-matrix1-21504
    grep "^enabled=1 mode=direct volts=0,0,0,0 .* commanded=0 lock=0 rc=0" /proc/axe_sec
    grep "^1 0 0 " /proc/axe_live
    grep " /mnt/data jffs2 ro," /proc/mounts'
dir=$(remote 'mktemp -d /var/run/axe-q.XXXXXX')
case "$dir" in /var/run/axe-q.??????) ;; *) exit 1 ;; esac
tar cf - matrix1.ko idl4k-nim.ko SHA256SUMS axe-direct-quad.py |
    remote "cd $dir && tar xf - && sha256sum -c SHA256SUMS"
old=$(sha256sum matrix1.ko)
new=$(sha256sum idl4k-nim.ko)
restore() {
    trap - EXIT INT TERM
    echo "Restoring direct mode from $dir"
    remote "set -e
        axe-satip stop
        axe-dvb try-nim $dir/matrix1.ko ${old%% *}
        axe-satip live
        grep '^enabled=1 mode=direct ' /proc/axe_sec
        cd $dir
        rm -f matrix1.ko idl4k-nim.ko SHA256SUMS axe-direct-quad.py launcher
        rmdir $dir" || { echo "Restore failed; keep $dir for recovery" >&2; exit 1; }
}
echo "RAM test: $dir"
# Keep the image's binary extraction, PID checks and web root together.
# Direct and Quattro use identical minisatip arguments; only SEC differs.
remote "cd $dir && sh -eu" <<'PREPARE'
sed 's@echo "$quad_slots" > /proc/axe_sec@echo quattro > /proc/axe_sec@' \
    "$(command -v axe-satip)" > launcher
test "$(grep -Fc 'echo quattro > /proc/axe_sec' launcher)" = 1
chmod 700 launcher
./launcher check
PREPARE
trap restore EXIT
trap 'exit 1' INT TERM
remote "set -e
    axe-satip stop
    axe-dvb try-nim $dir/idl4k-nim.ko ${new%% *}
    $dir/launcher live
    grep '^enabled=1 mode=quattro volts=18,13,18,13 high=3 ' /proc/axe_sec"
rc=0
python3 axe-direct-quad.py "$host" --quattro || rc=1
remote 'cat /proc/axe_sec /proc/axe_tune; dmesg | grep "AXE quattro" | tail -40'
exit "$rc"
