/* SPDX-License-Identifier: GPL-2.0-only */
#include "axe-ts-continuity.h"

/* STFE tag order. Only the live worker modifies the slot map and history.
 * The parameter setter requests a fresh baseline under delivery_lock.
 */
static bool dma_cc, cc_reset[4];
static u8 cc_index[4][8192];
static struct cc_slot {
	struct axe_ts_cc state;
	u8 age;
} cc_slots[4][PID_SLOTS];
static struct cc_stats {
	u32 packets, start_gaps, gaps, headers;
} cc_totals[4];

static inline void cc_map(int ch, int i, u16 old, u16 want)
{
	if (old < 8191 && cc_index[ch][old] == i + 1)
		cc_index[ch][old] = 0;
	if (want < 8191)
		cc_index[ch][want] = i + 1;
	cc_slots[ch][i].state.seen = 0;
	cc_slots[ch][i].age = 0;
}

/* Single worker, borrowed DMA pointers valid only within quad_batch. */
static const u8 *cc_last[PID_SLOTS];
static u8 cc_touched[PID_SLOTS];
static unsigned cc_used;

static inline void cc_finish(int ch)
{
	while (cc_used) {
		unsigned i = cc_touched[--cc_used];

		axe_ts_finish_batch(&cc_slots[ch][i].state, cc_last[i]);
		cc_last[i] = NULL;
	}
}

static inline void cc_observe(int ch, u16 pid, const u8 *ts)
{
	struct cc_stats *stats = &cc_totals[ch];
	int slot = cc_index[ch][pid];
	struct cc_slot *s;
	enum axe_ts_result rc;

	if (!dma_cc || !slot)
		return;
	if (cc_reset[ch]) {
		for (int i = 0; i < PID_SLOTS; i++) {
			cc_slots[ch][i].state.seen = 0;
			cc_slots[ch][i].age = 0;
		}
		cc_reset[ch] = false;
	}
	s = &cc_slots[ch][slot - 1];
	stats->packets++;
	if (s->age < 5)
		s->age++;
	bool first = !cc_last[slot - 1];

	rc = axe_ts_check_batch(&s->state, &cc_last[slot - 1], ts);
	if (first && cc_last[slot - 1])
		cc_touched[cc_used++] = slot - 1;
	if (rc == AXE_TS_OK)
		return;
	s->state.seen = 0;
	if (rc == AXE_TS_HEADER_ERROR) {
		stats->headers++;
		return;
	}
	if (s->age <= 4)
		stats->start_gaps++;
	else
		stats->gaps++;
	axe_ts_check_batch(&s->state, &cc_last[slot - 1], ts);
	if (first)
		cc_touched[cc_used++] = slot - 1;
}
