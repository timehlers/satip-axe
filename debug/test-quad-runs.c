// SPDX-License-Identifier: GPL-2.0-only
/* Host harness for the real driver loop; mock only kernel primitives and sinks. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define AXE_DVR_BLOCK
#define TS_BYTES 188
enum { DMX_TYPE_TS, DMX_TYPE_SEC, TS_PACKET, PID_SLOTS = 64 };
struct dvb_demux_feed {
	int type, pid, ts_type;
	struct { struct { bool is_filtering; } ts; } feed;
};
struct dvb_demux { int lock; struct dvb_demux_feed feed_list[5]; };
struct dvb_ringbuffer { int data, error, queue, space, size; };
struct axe_dmx {
	struct dvb_demux demux;
	struct { int lock, may_do_mmap; struct dvb_ringbuffer dvr_buffer; } dev;
	int reader;
} streams[1];
#define list_for_each_entry(f,h,m) for (f = *(h); f < *(h) + 5; f++)
#define READ_ONCE(x) (x)
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define spin_lock(p) assert((*(p))++ == 0)
#define spin_unlock(p) assert(--(*(p)) == 0)
#define spin_lock_irqsave(p,f) do { (f) = 1; spin_lock(p); } while (0)
#define spin_unlock_irqrestore(p,f) do { assert(f); spin_unlock(p); } while (0)
#define wake_up(p) ((void)++*(p))
#define dvb_ringbuffer_free(b) ((b)->space)
#define dvb_ringbuffer_avail(b) ((b)->size - 1 - (b)->space)
static int fail_write;
static int slow, shrink, video, epg;
static u8 recorded[32], sections_seen[32];
#define dvb_dmx_axe_batch_allowed() (!slow)
static int dvb_ringbuffer_write(struct dvb_ringbuffer *buf, const u8 *p, int len)
{
	assert(streams->dev.lock && streams->demux.lock && len <= buf->space);
	if (fail_write) return 0;
	buf->space -= len;
	for (int i = 0; i < len; i += TS_BYTES)
		recorded[video++] = p[i + 3];
	return len;
}
static void dvb_dmx_axe_packet_locked(struct dvb_demux *d, const u8 *p)
{
	assert(d->lock && !streams->dev.lock);
	if (p[2] == 1 || p[2] == 2) recorded[video++] = p[3];
	if (p[2] == 2 || p[2] == 3) sections_seen[epg++] = p[3];
	if (shrink) streams->dev.dvr_buffer.space = 0;
}
static void dvb_dmx_swfilter_packets(struct dvb_demux *d, const u8 *p, int count)
{
	spin_lock(&d->lock);
	for (int i = 0; i < count; i++)
		dvb_dmx_axe_packet_locked(d, p + TS_BYTES * i);
	spin_unlock(&d->lock);
}
#include "../kernel/drivers/quad-runs.h"

static void check_maps(void)
{
	struct pid_map m = {0};
	for (int i = 0; i < 8192; i++) {
		pid_map_add(&m, i, true);
		pid_map_add(&m, i, true);
	}
	assert(m.used == 256);
	pid_map_clear(&m, true);
	assert(!m.used);
	for (int i = 0; i < 256; i++)
		assert(!m.bits[i]);
}

int main(void)
{
	struct dvb_demux_feed *f = streams->demux.feed_list;
	check_maps();
	for (int i = 0; i < 5; i++) {
		f[i].pid = (int[]){1, 1, 2, 2, 3}[i];
		f[i].type = i < 3 ? DMX_TYPE_TS : DMX_TYPE_SEC;
		f[i].ts_type = TS_PACKET;
		f[i].feed.ts.is_filtering = true;
	}
	streams->reader = streams->dev.dvr_buffer.data = 1;
	streams->dev.dvr_buffer.size = 6 * TS_BYTES + 1;
	for (int mode = 0; mode < 5; mode++) {
		slow = mode == 1;
		shrink = mode == 2;
		f[1].pid = mode == 3 ? 0x2000 : 1;
		for (int seq = 0; seq < 4096; seq++) {
			sparse_pid = (seq & 2) != 0;
			u8 ts[6][TS_BYTES] = {0}, v[6], s[6];
			int nv = 0, ns = 0, fast = 0;
			for (int i = 0; i < 6; i++) {
				int pid = 1 + ((seq >> (2*i)) & 3);
				ts[i][0] = 0x47;
				ts[i][2] = pid;
				ts[i][3] = i;
				if (pid == 1) fast++;
				if (pid <= 2) v[nv++] = i;
				if (pid == 2 || pid == 3) s[ns++] = i;
			}
			video = epg = 0;
			run_stats[0] = (struct run_stats){0};
			streams->dev.dvr_buffer.space = mode == 4 ? 1 : sizeof(ts);
			quad_runs(0, ts[0], 6);
			struct run_stats *r = run_stats;
			assert(r->fallback == r->section + r->feed + r->disabled +
			       r->space + r->closed + r->error + r->mmap);
			assert(r->size == sizeof(ts) + 1);
			if (!mode) assert(r->peak == (unsigned)fast * TS_BYTES);
			if (mode == 1) assert(r->disabled == 6);
			if (mode == 3) assert(r->feed == 6);
			if (mode == 4) assert(r->space == 6);
			assert(!streams->demux.lock && !streams->dev.lock);
			assert(video == nv && epg == ns);
			assert(!memcmp(recorded, v, nv) && !memcmp(sections_seen, s, ns));
			if (!mode) assert(run_stats[0].packets == (unsigned)fast);
			if (mode && !shrink) assert(run_stats[0].fallback == 6);
		}
	}
	/* A partially built map before fallback must not leak into a later batch. */
	shrink = slow = 0;
	for (int i = 0; i < 8; i++) {
		u8 ts[TS_BYTES] = {0x47, 0x1f, 0xff};
		sparse_pid = (i & 2) != 0;
		streams->dev.dvr_buffer.space = sizeof(ts);
		f[0].pid = i % 2 ? 1 : 8191;
		f[1].pid = i == 2 ? 8192 : 1;
		video = epg = 0;
		quad_runs(0, ts, 1);
		assert(video == (i % 2 == 0 && i != 2));
	}
	struct dvb_ringbuffer *buf = &streams->dev.dvr_buffer;
	u8 packet[TS_BYTES] = {0x47, 0, 1};
	run_stats[0] = (struct run_stats){0};
	streams->reader = 0;
	quad_runs(0, packet, 1);
	streams->reader = streams->dev.may_do_mmap = 1;
	quad_runs(0, packet, 1);
	streams->dev.may_do_mmap = 0;
	fail_write = 1;
	quad_runs(0, packet, 1);
	assert(buf->error == -EOVERFLOW);
	quad_runs(0, packet, 1);
	assert(run_stats->closed == 1 && run_stats->mmap == 1 && run_stats->error == 1);
	assert(run_stats->fallback == 3 && run_stats->short_writes == 1 && run_stats->skipped == 1);
	puts("PASS 20480 mixed batches, sparse/dense switches, PID boundaries and DVR counters");
}
