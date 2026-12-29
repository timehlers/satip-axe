#!/bin/sh
# Run host regressions against the same patched VDR sources as the image.
set -eu
lab=$(cd "$(dirname "$0")" && pwd)
musl=$lab/../../tools/vdr-musl
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
tar xf "${1:?Pass the VDR 2.8.4 source archive}" --strip-components=1 -C "$work"
cd "$work"
for patchfile in "$musl"/patches/*.patch; do
    patch --fuzz=0 -p1 < "$patchfile"
done
patch --fuzz=0 -p1 < "$musl/pool/h264-scan.patch"
sed -n '/^  void ScanNalTail(/,/^  }$/p' remux.h > scan-tail.inc
g++ -O2 -Wall -Werror -I. "$lab/test-nal.cpp" -o test-nal
./test-nal
cp ringbuffer.c reference.c
patch --fuzz=0 -p1 < "$musl/pool/ring-throttle.patch"
grep -E '^#define (PERCENTAGE|IOTHROTTLE)' ringbuffer.c > thresholds.inc
sed -n '/^void cRingBuffer::UpdatePercentage/,/^}/p' reference.c | sed 's/::UpdatePercentage/::Reference/' > reference.inc
sed -n '/^void cRingBuffer::UpdatePercentage/,/^}/p' ringbuffer.c > candidate.inc
g++ -O2 -I. "$lab/test-throttle.cpp" -o test-throttle
./test-throttle
patch --fuzz=0 -p1 < "$musl/pool/ring-head.patch"
sed -n '/^int cRingBufferLinear::Put(/,/^}/p' reference.c | sed 's/::Put(/::Reference(/' > put-original.inc
sed -n '/^int cRingBufferLinear::Put(/,/^}/p' ringbuffer.c > put-test.inc
g++ -O2 -I. "$lab/test-ring-head.cpp" -o test-ring
./test-ring
g++ -O2 -Wall -Werror -pthread -I"$musl" "$lab/test-ts-pool.cpp" -o test-pool
./test-pool
g++ -O2 -Wall -Werror -pthread -I"$musl" "$lab/test-ts-wake.cpp" -o test-wake
./test-wake
g++ -O2 -Wall -Werror -I"$musl" "$lab/test-filter-pids.cpp" -o test-pids
./test-pids
patch --fuzz=0 -p1 < "$musl/pool/ts-pool.patch"
patch --fuzz=0 -p1 < "$musl/pool/ts-runs.patch"
sed -n '/^void cDevice::Action(void)/,/^}/p' device.c > device-action.inc
sed -n '/^bool cDvbDevice::GetTSPacket(/,/^}/p' dvbdevice.c >> device-action.inc
g++ -O2 -Wall -Werror -I. -I"$musl" "$lab/test-recorder-run.cpp" -o test-runs
./test-runs
