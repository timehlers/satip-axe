/* SPDX-License-Identifier: GPL-2.0-only */
#define AXE_PAT_TRACE
/* Only the ring worker updates these per-adapter observations. */
struct pat_sample {
	u32 epoch, starts;
	u16 tsid;
	u8 cc, open;
};
static struct pat_sample pat_state[4];

static int pat_id(const u8 *p)
{
	unsigned int pos = 4;

	if (p[0] != 0x47 || (p[1] & 0xdf) != 0x40 || p[2] ||
	    (p[3] & 0xd0) != 0x10)
		return -1;
	if (p[3] & 0x20)
		pos += 1 + p[4];
	if (pos >= TS_BYTES)
		return -1;
	pos += 1 + p[pos];
	/* Only the section header is needed, even for multi-packet PATs. */
	if (pos + 8 > TS_BYTES || p[pos] || !(p[pos + 1] & 0x80))
		return -1;
	return (p[pos + 3] << 8) | p[pos + 4];
}

static void observe_pat(int adapter, const u8 *p)
{
	struct pat_sample *s = &pat_state[adapter];
	int id = pat_id(p);
	u32 epoch = READ_ONCE(tune_epoch[adapter]);
	u8 open = !!(READ_ONCE(stream_locks) & BIT(adapter));

	if (id < 0)
		return;
	if (!s->starts || epoch != s->epoch || open != s->open || id != s->tsid)
		pr_notice("AXE PAT ring adapter=%d epoch=%u open=%u n=%u tsid=%d cc=%u prev=%u/%u\n",
			  adapter, epoch, open, s->starts + 1, id, p[3] & 15, s->tsid, s->cc);
	s->epoch = epoch;
	s->open = open;
	s->tsid = id;
	s->cc = p[3] & 15;
	s->starts++;
}
