/* SPDX-License-Identifier: GPL-2.0-only */
/* Worker-owned. Reopening requires a stable empty snapshot taken AFTER
 * the iteration which disabled both the XP70 slots and the IB bitmap. */
struct axe_boundary {
	u32 epoch, discarded;
	bool closed;
};

static inline bool boundary_ready(struct axe_boundary *b, u32 epoch,
				  bool locked, bool empty)
{
	if (b->epoch != epoch) {
		b->epoch = epoch;
		b->closed = true;
		return false;
	}
	if (!locked)
		b->closed = true;
	else if (empty)
		b->closed = false;
	return !b->closed;
}
