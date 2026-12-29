/* SPDX-License-Identifier: GPL-2.0-only */
#include "quad-cc.h"

static u32 bad_ts[4];
static u8 batch[32 * TS_BYTES] __aligned(32);

static void quad_batch(int ch, const u8 *ring, u32 off, int pending)
{
	while (pending) {
		const u8 *src = ring + off, *data = src;
		int valid = 0, n = min(pending, 32);

		n = min_t(int, n, (TP_OUTPUT - off) / TS_BYTES);
		for (int j = 0; j < n; j++) {
			const u8 *ts = src + j * TS_BYTES;
			u16 pid = ((ts[1] & 31) << 8) | ts[2];

			cc_observe(ch, pid, ts);

			if (ts[0] != 0x47 || (ts[1] & 0x80) || !(ts[3] & 0x30)) {
				bad_ts[ch]++;
				continue;
			}
			if (valid != j) {
				/* Compact only if a gap precedes a valid packet.
				 * XP70 cannot reuse src until drain_channel acks it.
				 */
				if (data == src) {
					memcpy(batch, src, valid * TS_BYTES);
					data = batch;
				}
				memcpy(batch + valid * TS_BYTES, ts, TS_BYTES);
			}
			valid++;
#ifdef AXE_PAT_TRACE
			if (!pid)
				observe_pat(ch ^ 1, ts);
#endif
		}
		cc_finish(ch);
		if (valid) {
#ifdef AXE_PID_RUNS
			quad_runs(ch ^ 1, data, valid);
#else
			dvb_dmx_swfilter_packets(&streams[ch ^ 1].demux, data, valid);
#endif
		}
		off = (off + n * TS_BYTES) % TP_OUTPUT;
		pending -= n;
	}
}

static void quad_report(int ch)
{
#ifdef AXE_PID_RUNS
	struct run_stats *r = &run_stats[ch ^ 1];

	pr_notice("AXE runs adapter=%d packets=%u calls=%u fallback=%u\n",
		  ch ^ 1, r->packets, r->calls, r->fallback);
	memset(r, 0, sizeof(*r));
#endif
}
