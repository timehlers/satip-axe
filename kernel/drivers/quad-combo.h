/* SPDX-License-Identifier: GPL-2.0-only */
/* Cut 2, one TP: 8192 bits indexed by the 13-bit PID. */
#define AXE_PID_WORDS 256
#define AXE_PID_SETUP 0x80000368U
#define AXE_EVENTS 0x0000ff36U
#define AXE_THRESHOLD (0x80000000U | (7 * 188))

static inline u32 axe_fill(u32 wp, u32 rp)
{
	/* Vendor v1 monitor subtracts the inclusive top on wrap. */
	return (wp >= rp ? wp - rp : TP_INPUT - 1 - rp + wp) / TP_STRIDE;
}

static inline void axe_pid_change(u32 *table, u16 pid, bool add)
{
	if (pid >= 8192)
		return;
	if (add)
		table[pid >> 5] |= 1U << (pid & 31);
	else
		table[pid >> 5] &= ~(1U << (pid & 31));
}

static inline int axe_idle(void __iomem *s, int ch)
{
	for (int n = 0; n < 10; n++) {
		if (readl(s + 0xc1c) & BIT(ch))
			return 0;
		usleep_range(1000, 1200);
	}
	return -ETIMEDOUT;
}

static inline int axe_dreq(void __iomem *s, int ch)
{
	u32 mode = readl(s + 0xc24) | BIT(ch);

	writel(mode, s + 0xc24);
	writel(TP_RECORDS, s + 0xe00 + 4 * ch);
	writel(0, s + 0xe40 + 4 * ch);
	writel(BIT(16 + ch), s + 0xc08);
	if (readl(s + 0xc24) != mode || readl(s + 0xc08) ||
	    readl(s + 0xe00 + 4 * ch) != TP_RECORDS ||
	    readl(s + 0xe40 + 4 * ch))
		return -EIO;
	return 0;
}

static inline int axe_powerdown(void __iomem *ctrl)
{
	writel(1, ctrl + 0x14);
	for (int n = 0; n < 100; n++) {
		if (readl(ctrl + 0x18) & 0x1e)
			return 0;
		usleep_range(1000, 1200);
	}
	return -ETIMEDOUT;
}
