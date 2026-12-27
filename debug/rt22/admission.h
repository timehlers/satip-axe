/* Third-slot quota in eighths. Leave a dead band for tick noise. */
static inline unsigned next_quota(unsigned quota, unsigned idle_pct, unsigned wait_us)
{
	if (idle_pct < 12 && quota < 8)
		return quota + 1;
	if (idle_pct > 16 && wait_us >= 1000 && quota)
		return quota - 1;
	return quota;
}

/* Lab only: release one in eight third-slot attempts to the host. */
static inline unsigned assist_quota(unsigned quota, unsigned idle_pct)
{
	if (idle_pct < 5)
		return 8;
	if (idle_pct >= 10)
		return 7;
	return quota;
}

static int admit_third(unsigned quota, unsigned *phase)
{
	*phase += quota;
	if (*phase < 8)
		return 0;
	*phase -= 8;
	return 1;
}
