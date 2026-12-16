/* SPDX-License-Identifier: GPL-2.0-only */
#include "axe-ts-continuity.h"

/* Same probe PIDs as axe_debug/xp70-start; indexed by STFE tag, not FE. */
static const u16 tracked[4][4] = {
	{ 6110, 6120 }, { 5101, 5102 }, { 5401, 5402, 5201, 5202 }, { 6510, 6520 }
};
struct sample {
	struct axe_ts_cc cc;
	u32 packets, gaps, headers;
};
/* Only the live worker touches this storage. Synthetic tests use ring_push. */
static u32 bad_ts[4];
static struct sample samples[4][4];
static u8 batch[32 * TS_BYTES] __aligned(32);

static void quad_batch(int ch, const u8 *ring, u32 off, int pending)
{
	while (pending) {
#ifndef AXE_SKIP_CC_PROBES
		const u8 *last[4] = {};
#endif
		const u8 *src = ring + off, *data = src;
		int valid = 0, n = min(pending, 32);

		n = min_t(int, n, (TP_OUTPUT - off) / TS_BYTES);
		for (int j = 0; j < n; j++) {
			const u8 *ts = src + j * TS_BYTES;
#if defined(AXE_PAT_TRACE) || !defined(AXE_SKIP_CC_PROBES)
			u16 pid = ((ts[1] & 31) << 8) | ts[2];
#endif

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
#ifndef AXE_SKIP_CC_PROBES
			for (int i = 0; i < 4; i++) {
				struct sample *s = &samples[ch][i];
				enum axe_ts_result rc;

				if (!pid || tracked[ch][i] != pid)
					continue;
				s->packets++;
				rc = axe_ts_check_batch(&s->cc, &last[i], ts);
				if (rc != AXE_TS_OK) {
					s->cc.seen = 0;
					if (rc == AXE_TS_CC_ERROR) {
						s->gaps++;
						axe_ts_check_batch(&s->cc, &last[i], ts);
					} else {
						s->headers++;
					}
				}
				break;
			}
#endif
		}
#ifndef AXE_SKIP_CC_PROBES
		for (int i = 0; i < 4; i++)
			axe_ts_finish_batch(&samples[ch][i].cc, last[i]);
#endif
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
	for (int i = 0; i < 4; i++) {
		struct sample *s = &samples[ch][i];

		if (s->packets)
			pr_notice("AXE CC adapter=%d pid=%04x packets=%u gaps=%u headers=%u\n",
				  ch ^ 1, tracked[ch][i], s->packets, s->gaps, s->headers);
	}
}
