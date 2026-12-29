#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Standalone BusyBox ash may select applets before PATH. Bind fixtures
# explicitly so the test never reads the host kernel or service logs.
sed -e "s|/proc/|$tmp/proc/|g;s|/sys/module/|$tmp/sys/module/|g;s|/sys/class/|$tmp/sys/class/|g" \
    -e "s|(dmesg |($tmp/dmesg |;s|(logread |($tmp/logread |" \
    -e "s|pidof minisatip|$tmp/pidof minisatip|g;s|sleep 2|$tmp/sleep 2|" \
    -e "s|/bin/axe-nand-health|$tmp/axe-nand-health|g" rootfs/sbin/axe-report > "$tmp/report"
cd "$tmp"
mkdir -p proc/123 proc/net proc/sys/kernel
mkdir -p sys/module/idl4k_nim/parameters
mkdir -p sys/module/axe_rt/parameters sys/module/printk/parameters
echo '4 4 1 4' > proc/sys/kernel/printk
echo N > sys/module/printk/parameters/ignore_loglevel
echo Y > sys/module/idl4k_nim/parameters/extra_ring
echo Y > sys/module/axe_rt/parameters/submit_wake
echo 768 > sys/module/axe_rt/parameters/ticket_last
echo 0 > sys/module/idl4k_nim/parameters/bamp_db
echo Y > sys/module/idl4k_nim/parameters/idle_pm
echo N > sys/module/idl4k_nim/parameters/dma_cc
echo N > sys/module/idl4k_nim/parameters/standby
echo 3 > sys/module/idl4k_nim/parameters/open_mask
touch proc/net/dev proc/sys/kernel/tainted proc/mounts proc/meminfo proc/interrupts proc/stat
echo '120 99' > proc/uptime
printf '%s\0' minisatip -j 0:14-1210-253,1:15-1420 -o private:9000 -p http://192.168.1.3/token -q '*:30-15' > proc/123/cmdline
printf '%s\n' '#!/bin/sh' 'echo 123' > pidof
printf '%s\n' '#!/bin/sh' 'exit 0' > sleep
printf '%s\n' '#!/bin/sh' 'echo "private minisatip[123]: minisatip version v2.0.227~c810d6f private"' > logread
printf '%s\n' '#!/bin/sh' 'echo "<5>AXE SEC switch adapter=1 type=committed port=2 data=f4 rc=0 private"' \
    'echo "AXE PAT command adapter=1 cmd=private"' 'echo "other secret"' \
    'echo "AXE SEC burst adapter=0 step=private select=-5 fifo=0 restore=1 pin=253"' \
    'echo "AXE XP70 failed rc=-110; cold power cycle required token=private"' \
    'echo "AXE idle rx=2 park=1 mask=c private"' > dmesg
chmod +x sleep logread dmesg pidof
sh report > result
grep -qx 'printk=4 4 1 4 ignore_loglevel=N' result
grep -qx 'idl4k_nim extra_ring=Y' result
grep -qx 'axe_rt submit_wake=Y' result
grep -qx 'axe_rt ticket_last=768' result
grep -q 'axe_live unavailable' result
grep -qx 'idl4k_nim bamp_db=0' result
grep -qx 'idl4k_nim idle_pm=Y' result
grep -qx 'idl4k_nim dma_cc=N' result
grep -qx 'idl4k_nim standby=N' result
grep -qx 'idl4k_nim standby_fault=unknown' result
grep -qx 'idl4k_nim open_mask=3' result
grep -qx 'AXE SEC burst adapter=0 select=-5 fifo=0 restore=1' result
grep -qx 'AXE XP70 failed rc=-110; cold power cycle required' result
grep -qx 'AXE idle rx=2 park=1 mask=c' result
grep -q '0:14-1210 pin=set' result
grep -q 'minisatip version v2.0.227~c810d6f' result
grep -q 'type=committed port=2 data=f4 rc=0' result
if grep -Eq '253|private|secret|192\.168|token' result; then exit 1; fi
echo 'adapter=1 drained=25 dma_cc=0 cc_packets=12 cc_start_gaps=1 cc_gaps=0 cc_headers=0' > proc/axe_flow
mkdir -p sys/module/axe_flex_ro/parameters sys/class/mtd/mtd4
mkdir sys/class/mtd/mtd4ro
echo 'id=2cf1809502 onfi=10 bits_per_cell=1 required=4/512 active=1/256' > sys/module/axe_flex_ro/parameters/nand_info
echo 8 > sys/class/mtd/mtd4/corrected_bits
echo 0 > sys/class/mtd/mtd4/ecc_failures
sh report --watch > result
grep -qx 'axe_flex_ro nand_info=id=2cf1809502 onfi=10 bits_per_cell=1 required=4/512 active=1/256' result
grep -qx 'mtd4 corrected_bits=8 ecc_failures=0 bad_blocks=unknown' result
if grep -q '^mtd4ro ' result; then exit 1; fi
test "$(grep -c 'adapter=1 drained=25 dma_cc=0 cc_packets=12 cc_start_gaps=1 cc_gaps=0 cc_headers=0' result)" = 16
if sh report --bad; then exit 1; fi
echo 'PASS report filtering, missing nodes, watch and usage'
