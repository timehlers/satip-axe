/* SPDX-License-Identifier: GPL-2.0-only */
struct run_stats { u32 packets, calls, fallback; };
static struct run_stats run_stats[4];

/* Section PIDs always go through the core, including overlapping DVR PIDs. */
static void quad_runs(int a, const u8 *ts, int count)
{
	struct axe_dmx *s = &streams[a];
	struct dvb_demux *d = &s->demux;
	struct run_stats *stats = &run_stats[a];
	struct dvb_demux_feed *f;
	unsigned long flags;
	bool ready;
#ifdef AXE_DVR_BLOCK
	/* Only the single XP70 worker calls quad_runs. */
	static u32 accepted[8192 / 32];
	static u32 sections[8192 / 32];
	bool mixed = false;
	struct dvb_ringbuffer *buf = &s->dev.dvr_buffer;
	int start = 0;
	bool wrote = false;
#endif

	spin_lock_irqsave(&d->lock, flags);
	spin_lock(&s->dev.lock);
	ready = !s->dev.may_do_mmap && READ_ONCE(s->reader) &&
		s->dev.dvr_buffer.data && !s->dev.dvr_buffer.error &&
		dvb_ringbuffer_free(&s->dev.dvr_buffer) >= count * TS_BYTES;
	spin_unlock(&s->dev.lock);
	if (!ready)
		goto fallback;
#ifdef AXE_DVR_BLOCK
	if (!dvb_dmx_axe_batch_allowed())
		goto fallback;
	memset(accepted, 0, sizeof(accepted));
#endif
	list_for_each_entry(f, &d->feed_list, list_head) {
#ifdef AXE_DVR_BLOCK
		if (f->type == DMX_TYPE_SEC && f->pid < 0x2000) {
			if (!mixed)
				memset(sections, 0, sizeof(sections));
			mixed = true;
			sections[f->pid >> 5] |= 1U << (f->pid & 31);
			continue;
		}
#endif
		if (f->type != DMX_TYPE_TS || f->pid >= 0x2000 ||
		    f->ts_type != TS_PACKET)
			goto fallback;
#ifdef AXE_DVR_BLOCK
		if (f->feed.ts.is_filtering)
			accepted[f->pid >> 5] |= 1U << (f->pid & 31);
#endif
	}
#ifdef AXE_DVR_BLOCK
	/* Recheck under the same lock as dmxdev resize and release. A block
	 * never crosses adapters and cannot exceed the reserved free space. */
	spin_lock(&s->dev.lock);
	if (!buf->data || buf->error || !READ_ONCE(s->reader) ||
	    dvb_ringbuffer_free(buf) < count * TS_BYTES) {
		spin_unlock(&s->dev.lock);
		goto fallback;
	}
	for (int i = 0; i <= count; i++) {
		bool section = false;

		if (i < count) {
			const u8 *p = ts + i * TS_BYTES;
			u16 pid = ((p[1] & 31) << 8) | p[2];

			section = mixed && (sections[pid >> 5] & (1U << (pid & 31)));
			if (!section && (accepted[pid >> 5] & (1U << (pid & 31))))
				continue;
		}
		if (i > start) {
			int len = (i - start) * TS_BYTES;

			wrote = true;
			if (dvb_ringbuffer_write(buf, ts + start * TS_BYTES, len) != len) {
				buf->error = -EOVERFLOW;
				break;
			}
			stats->packets += i - start;
			stats->calls++;
		}
		start = i + 1;
		if (section) {
			/* Core callbacks take dev.lock. Never replay a delivered prefix
			 * if the DVR is resized or closed while that lock is dropped.
			 */
			spin_unlock(&s->dev.lock);
			dvb_dmx_axe_packet_locked(d, ts + i * TS_BYTES);
			stats->fallback++;
			spin_lock(&s->dev.lock);
			if (!buf->data || buf->error || !READ_ONCE(s->reader) ||
			    dvb_ringbuffer_free(buf) < (count - start) * TS_BYTES) {
				spin_unlock(&s->dev.lock);
				stats->fallback += count - start;
				for (; start < count; start++)
					dvb_dmx_axe_packet_locked(d, ts + start * TS_BYTES);
				goto wake;
			}
		}
	}
	spin_unlock(&s->dev.lock);
wake:
	if (wrote)
		wake_up(&buf->queue);
#else
	while (count) {
		u16 pid = ((ts[1] & 31) << 8) | ts[2];
		int n = 1;

		while (n < count && (ts[n * TS_BYTES + 1] & 31) == (ts[1] & 31) &&
		       ts[n * TS_BYTES + 2] == ts[2])
			n++;
		list_for_each_entry(f, &d->feed_list, list_head) {
			if (f->pid != pid || !f->feed.ts.is_filtering)
				continue;
			f->cb.ts(ts, n * TS_BYTES, NULL, 0, &f->feed.ts,
				 &f->buffer_flags);
			stats->packets += n;
			stats->calls++;
			break;
		}
		ts += n * TS_BYTES;
		count -= n;
	}
#endif
	spin_unlock_irqrestore(&d->lock, flags);
	return;
fallback:
	spin_unlock_irqrestore(&d->lock, flags);
	stats->fallback += count;
	dvb_dmx_swfilter_packets(d, ts, count);
}
