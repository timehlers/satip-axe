#!/bin/sh
# Run on the same LAN as the AXE, wrapping a foreground test command.
set -eu
host=192.168.1.13
box() {
    ssh -nxT -o BatchMode=yes -o ConnectTimeout=6 -o ServerAliveInterval=4 \
        -o ServerAliveCountMax=2 "root@$host" "$@"
}
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp -d /tmp/axe-rc5-net.XXXXXX)
echo "Evidence: $out"
target=$(box 'set -e
    test -f /etc/axe-usb-wdt
    grep -q "^100-rc5-" /sys/module/idl4k_nim/version
    grep -q "^active " /tmp/axe-runtime-wdt
    grep -qx Y /sys/module/axe_wdt_reset/parameters/armed
    test ! -d /sys/module/netconsole
    set -- $SSH_CONNECTION
    echo "$1"') || { echo "Need RC5 USB WDT, armed, no existing netconsole"; exit 1; }
case "$target" in 192.168.1.*) ;; *) echo "Need direct LAN SSH"; exit 1 ;; esac
case "$target" in *[!0-9.]*) exit 1 ;; esac
mac=$(box "awk '\$1==\"$target\" && \$3==\"0x2\" && \$6==\"eth0\" {print \$4; exit}' /proc/net/arp")
printf '%s\n' "$mac" | grep -Eq '^([[:xdigit:]]{2}:){5}[[:xdigit:]]{2}$' ||
    { echo "No direct eth0 ARP entry for $target"; exit 1; }
(cd "$out" && exec python3 "$here/axe-netconsole.py" "$target" "$host") > "$out/receiver" &
listener=$!
loaded=no
cleanup() {
    rc=$?
    trap - EXIT
    trap '' INT TERM HUP
    if [ "$loaded" = yes ]; then
        box 'rmmod netconsole' || { echo "Check lsmod after recovery"; rc=1; }
    fi
    kill "$listener" 2>/dev/null || :
    wait "$listener" 2>/dev/null || :
    echo "Evidence: $out"
    exit "$rc"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP
wait_for() {
    for i in 1 2 3 4 5; do
        kill -0 "$listener" 2>/dev/null || return 1
        grep -Fq "$1" "$out/receiver" && return 0
        sleep 1
    done
    echo "Missing $1; check UDP 6666 on $target"
    return 1
}
wait_for "UDP $target:6666"
box "modprobe netconsole netconsole=+6665@$host/eth0,6666@$target/$mac"
loaded=yes
probe() {
    msg="AXE-net-${out##*.}-$1"
    box "echo '<3>$msg' > /dev/kmsg"
    wait_for "$msg"
    echo "Netconsole $1 OK ($target)"
}
probe start
export TMPDIR="$out"
if [ "$#" -gt 0 ]; then
    "$@"
else
    test -x /tmp/axe-ts-check || { echo "Missing /tmp/axe-ts-check"; exit 1; }
    box 'grep -q "commanded=0 lock=0 rc=0" /proc/axe_sec'
    echo "FE1 ARD, 20 s, stock RC5"
    rc=0
    curl -fsS --connect-timeout 5 --max-time 20 -o "$out/ard.ts" \
        "http://$host:8080/?src=1&fe=1&freq=11493&pol=h&msys=dvbs2&sr=22000&mtype=8psk&fec=23&pids=0,5100,5101,5102" \
        2>"$out/curl.log" || rc=$?
    if [ "$rc" != 28 ] || [ ! -s "$out/ard.ts" ]; then
        cat "$out/curl.log" >&2
        exit 1
    fi
    /tmp/axe-ts-check "$out/ard.ts" > "$out/ts-check"
    cat "$out/ts-check"
    for pid in 13ed 13ee; do
        grep -Eq "^pid=$pid packets=[1-9][0-9]* cc_gaps=0 bad_headers=0 scrambled=0 " "$out/ts-check" || exit 1
    done
    grep -q 'bad_sync=0 ' "$out/ts-check"
fi
probe end
