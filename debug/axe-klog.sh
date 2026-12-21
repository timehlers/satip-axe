#!/bin/sh
# Run on the monitoring host. Keep each reconnect's ring replay separate.
set -eu
host=${1:?usage: sh axe-klog.sh BOX_IP}
umask 077
dir=$(mktemp -d ./axe-klog.XXXXXXXX)
echo "Private logs: $dir (Ctrl+C to stop)"
trap 'exit 130' INT TERM
attempt=0
while :; do
    attempt=$((attempt + 1))
    file=$dir/$attempt.log
    echo "$(date -u) connecting: $file"
    rc=0
    ssh -x -T -n -o BatchMode=yes -o ConnectTimeout=5 \
        -o ServerAliveInterval=5 -o ServerAliveCountMax=3 "root@$host" \
        'echo "# connected"; cat /proc/uptime /tmp/axe-runtime-wdt; exec /sbin/axe-klog' \
        > "$file" || rc=$?
    echo "$(date -u) disconnected rc=$rc" | tee -a "$file"
    case $rc in
        255) sleep 5 ;;
        *) exit "$rc" ;;
    esac
done
