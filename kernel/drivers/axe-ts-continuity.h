/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef AXE_TS_CONTINUITY_H
#define AXE_TS_CONTINUITY_H

#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

#define AXE_TS_BYTES 188U

struct axe_ts_cc {
	unsigned char last[AXE_TS_BYTES];
	unsigned int seen;
	unsigned int duplicate;
};

enum axe_ts_result {
	AXE_TS_OK,
	AXE_TS_HEADER_ERROR,
	AXE_TS_CC_ERROR,
};

/* Keep the referenced packets intact until axe_ts_finish_batch(). */
static inline enum axe_ts_result
axe_ts_check_batch(struct axe_ts_cc *state, const unsigned char **last,
		   const unsigned char *ts)
{
	const unsigned char *prev = *last ? *last : state->last;
	unsigned int afc = (ts[3] >> 4) & 3;
	unsigned int cc = ts[3] & 15;
	unsigned int discontinuity = 0;

	if (ts[0] != 0x47 || (ts[1] & 0x80) || !afc)
		return AXE_TS_HEADER_ERROR;
	if (afc & 2) {
		if ((afc == 2 && ts[4] != 183) || (afc == 3 && ts[4] > 182))
			return AXE_TS_HEADER_ERROR;
		discontinuity = ts[4] && (ts[5] & 0x80);
	}
	if (state->seen && (afc & 1) && !state->duplicate &&
	    prev[3] == ts[3] && !memcmp(prev, ts, AXE_TS_BYTES)) {
		state->duplicate = 1;
		return AXE_TS_OK;
	}
	if (state->seen && !discontinuity &&
	    cc != (((prev[3] & 15) + (afc & 1)) & 15))
		return AXE_TS_CC_ERROR;
	*last = ts;
	state->seen = 1;
	state->duplicate = 0;
	return AXE_TS_OK;
}

static inline void
axe_ts_finish_batch(struct axe_ts_cc *state, const unsigned char *last)
{
	if (last && state->seen)
		memcpy(state->last, last, AXE_TS_BYTES);
}

static inline enum axe_ts_result
axe_ts_check(struct axe_ts_cc *state, const unsigned char *ts)
{
	const unsigned char *last = NULL;
	enum axe_ts_result result = axe_ts_check_batch(state, &last, ts);

	axe_ts_finish_batch(state, last);
	return result;
}

#endif
