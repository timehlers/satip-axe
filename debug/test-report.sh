#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Redirect only the receiver nodes and commands in a disposable copy.
sed -e "s|/proc/|$tmp/proc/|g;s|/sys/|$tmp/sys/|g" \
    -e "s|^export PATH=|export PATH=$tmp:|" rootfs/sbin/axe-report > "$tmp/report"
cd "$tmp"
mkdir -p proc/123 proc/net proc/sys/kernel
mkdir -p sys/module/idl4k_nim/parameters
echo 0 > sys/module/idl4k_nim/parameters/bamp_db
touch proc/net/dev proc/sys/kernel/tainted proc/mounts proc/meminfo proc/interrupts proc/stat
echo '120 99' > proc/uptime
printf '%s\0' minisatip -j 0:14-1210-253,1:15-1420 -o private:9000 -p http://192.168.1.3/token -q '*:30-15' > proc/123/cmdline
printf '%s\n' '#!/bin/sh' 'echo 123' > pidof
printf '%s\n' '#!/bin/sh' 'exit 0' > sleep
printf '%s\n' '#!/bin/sh' 'echo "private minisatip[123]: minisatip version v2.0.227~c810d6f private"' > logread
printf '%s\n' '#!/bin/sh' 'echo "<5>AXE SEC switch adapter=1 type=committed port=2 data=f4 rc=0 private"' \
    'echo "AXE PAT command adapter=1 cmd=private"' 'echo "other secret"' > dmesg
chmod +x sleep logread dmesg pidof
sh report > result
grep -q 'axe_live unavailable' result
grep -qx 'idl4k_nim bamp_db=0' result
grep -q '0:14-1210 pin=set' result
grep -q 'minisatip version v2.0.227~c810d6f' result
grep -q 'type=committed port=2 data=f4 rc=0' result
if grep -Eq '253|private|secret|192\.168|token' result; then exit 1; fi
echo 'adapter=1 drained=25' > proc/axe_flow
mkdir -p sys/module/axe_flex_ro/parameters sys/class/mtd/mtd4
mkdir sys/class/mtd/mtd4ro
echo 'id=2cf1809502 onfi=10 bits_per_cell=1 required=4/512 active=1/256' > sys/module/axe_flex_ro/parameters/nand_info
echo 8 > sys/class/mtd/mtd4/corrected_bits
echo 0 > sys/class/mtd/mtd4/ecc_failures
sh report --watch > result
grep -qx 'axe_flex_ro nand_info=id=2cf1809502 onfi=10 bits_per_cell=1 required=4/512 active=1/256' result
grep -qx 'mtd4 corrected_bits=8 ecc_failures=0 bad_blocks=unknown' result
if grep -q '^mtd4ro ' result; then exit 1; fi
test "$(grep -c 'adapter=1 drained=25' result)" = 16
if sh report --bad; then exit 1; fi
echo 'PASS report filtering, missing nodes, watch and usage'
