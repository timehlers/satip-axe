#!/bin/sh
# Run over SSH on a booted release candidate. Do not start services or tune.
set -eu
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
failed=0
check() {
    label=$1
    shift
    if "$@"; then
        echo "PASS $label"
    else
        echo "FAIL $label"
        failed=1
    fi
}
echo "kernel=$(uname -r)"
for program in chronyd chronyc ethtool nano addr2line iperf3 oscamd nandwrite2 \
    senddsq minisatip dropbear dbclient dropbearkey dropbearconvert scp openssl; do
    check "$program" test -x "$(command -v "$program" || :)"
done
check sftp-server test -x /usr/libexec/sftp-server
check upgrade-fw-path test "$(command -v upgrade-fw || :)" = /sbin/upgrade-fw
# With no arguments the updater must print usage before opening any device.
updater_usage() {
    rc=0
    usage=$(/sbin/upgrade-fw 2>&1) || rc=$?
    [ "$rc" = 2 ] && printf '%s\n' "$usage" | grep -Fq 'usage: upgrade-fw '
}
check upgrade-fw-exec updater_usage
check openssl-version openssl version
for service in dropbear minisatip oscamd crond chronyd; do
    if pidof "$service" >/dev/null; then
        echo "$service: running"
    else
        echo "$service: not running"
    fi
done
for alias in /dev/ttyUSB*; do
    [ -L "$alias" ] || continue
    check "$alias" test -c "$alias"
done
history=/root/.ash_history
if [ -s "$history" ]; then
    echo "ash history present (contents omitted)"
else
    echo "ash history empty or absent"
fi
gain=/sys/module/idl4k_nim/parameters/bamp_db
if [ -r "$gain" ]; then
    echo "STV6120 gain: $(cat "$gain") dB"
else
    echo "STV6120 gain unavailable"
fi
# axe-satip passes the first eth0 IPv4 address to minisatip's -U.
address=$(ip -4 addr show dev eth0 | awk '$1=="inet" {split($2,a,"/"); print a[1]; exit}')
for page in status.html satfinder.html; do
    check "$page installed" test -s "/usr/share/minisatip/html/$page"
    if pidof minisatip >/dev/null; then
        if [ -n "$address" ]; then
            check "$page HTTP" wget -Y off -q -T 5 -O /dev/null "http://$address:8080/$page"
        else
            echo "FAIL $page HTTP: no IPv4 address on eth0"
            failed=1
        fi
    fi
done
exit "$failed"
