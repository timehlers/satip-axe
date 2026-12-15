/* SPDX-License-Identifier: GPL-2.0-only */
/* Port of wait_dual_satip/poll_dual_update_pids. Filters are indexed
 * by STFE tag, whereas SEC publishes adapter bits. Caller holds pid_lock.
 */
static u8 requested_adapters(void)
{
	u8 mask = 0;

	for (int ch = 0; ch < 4; ch++)
		for (int i = 0; i < PID_SLOTS; i++)
			if (filters[ch][i].refs) {
				mask |= BIT(ch ^ 1);
				break;
			}
	return mask;
}

static u16 applied[4][PID_SLOTS];

static inline u8 pending_inputs(u8 locks, u8 feeds, u8 started_ib)
{
	u8 ready = locks & feeds;
	u8 tags = ((ready & 5) << 1) | ((ready & 10) >> 1);

	return tags & ~started_ib;
}

static int sync_filters(void __iomem *r, u8 locks)
{
	for (int ch = 0; ch < 4; ch++) {
		bool enabled = locks & BIT(ch ^ 1);

		for (int i = 0; i < PID_SLOTS; i++) {
			struct live_pid *f = &filters[ch][i];
			u16 want = enabled && f->refs ? f->pid : PID_UNUSED;
			u16 old = applied[ch][i];
			int ret;

			if (want == old)
				continue;
			ret = set_pid(r, ch, i, want);
			if (ret)
				return ret;
			applied[ch][i] = want;
			if (old != PID_UNUSED)
				for (int k = 0; k < 4; k++)
					if (tracked[ch][k] == old)
						memset(&samples[ch][k].cc, 0,
						       sizeof(samples[ch][k].cc));
		}
	}
	return 0;
}
