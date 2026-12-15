/* SPDX-License-Identifier: GPL-2.0-only */
/* Cut 2 pipeline +0x60 -> 0x44a0. Fixed producer snapshots bound IRQ work.
 * There are no STAPI subscribers here; consume notifications for statistics.
 * Payload ownership remains with the QWRITE worker. */
struct axe_events {
	u32 seen, signals, blocks, invalid, dreq, inject;
};

static inline void axe_events_ack(void __iomem *r, struct axe_events *e, u32 bits)
{
	void __iomem *q = r + 0x44a0;

	if (!bits)
		return;
	writel(bits, r + TP_CLEAR);
	e->seen |= bits;
	if (bits & 4) {
		u32 wp = readl(q), rp = readl(q + 4);

		if (wp >= 32 || rp >= 32) {
			writel(readl(r + TP_MASK) & ~4U, r + TP_MASK);
			e->invalid++;
		} else {
			while (rp != wp) {
				rp = (rp + 1) & 31;
				e->blocks++;
			}
			writel(rp, q + 4);
		}
	}
	if (bits & 2) {
		u8 rp = readb(q + 8), wp = readb(q + 9);

		while (rp != wp) {
			if (readb(q + 68 + rp) >= 96)
				e->invalid++;
			rp++;
			e->signals++;
		}
		writeb(rp, q + 8);
	}
	if (bits & 0x30)
		WRITE_ONCE(e->dreq, e->dreq + 1);
	/* No software injector is allocated by this driver. */
	e->inject |= bits >> 8;
	readl(r + TP_STATUS);
}
