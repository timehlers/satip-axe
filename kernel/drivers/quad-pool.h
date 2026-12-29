/* SPDX-License-Identifier: GPL-2.0-only */
/* Compact DVR storage: oldest -> optional middle -> DVB writer. */
#ifdef __KERNEL__
#include <linux/mm.h>
#include <linux/poll.h>
#include <linux/dvb/dmx.h>
#endif
#define RESERVE_BYTES (61440U * 188U)
#define POOL_LIMIT 4
#define POOL_FLOOR (32U << 20)
static DEFINE_MUTEX(pool_alloc_lock);
#define POOL_PAGES(n) ((long)(((n) + (1U << PAGE_SHIFT) - 1) >> PAGE_SHIFT))
static u32 tune_epoch[4];
static bool extra_ring = true;
module_param(extra_ring, bool, 0600);
#ifdef __KERNEL__
MODULE_PARM_DESC(extra_ring, "Allow bounded extra DVR rings for nonblocking readers");
#endif
static atomic_t loans = ATOMIC_INIT(0);
static struct prefix {
	struct dvb_ringbuffer old;
	struct dvb_ringbuffer middle;
	u32 second, recovered, gap_bytes;
	u32 epoch, grows, frees, denied, peak, max_us, total_us;
	u32 limit_hits, low_mem, alloc_fail, stale, lock_busy;
	u32 rotations, moved_pkts, move_us, move_max_us, error_fill;
	unsigned long retry;
} prefixes[4];

static void pool_time(struct prefix *p, ktime_t start)
{
	u32 us = ktime_us_delta(ktime_get(), start);
	p->total_us += us;
	p->max_us = max(p->max_us, us);
}

static void pool_release(struct prefix *p, struct dvb_ringbuffer *ring)
{
	u8 *mem = ring->data;

	if (mem) {
		ktime_t start = ktime_get();

		WRITE_ONCE(ring->data, NULL);
		vfree(mem);
		atomic_dec(&loans);
		p->frees++;
		pool_time(p, start);
	}
}

static void pool_drop(struct axe_dmx *s)
{
	struct prefix *p = &prefixes[s - streams];

	p->gap_bytes = 0;
	pool_release(p, &p->middle);
	pool_release(p, &p->old);
}

static unsigned pool_fill(unsigned ad, struct dvb_ringbuffer *buf)
{
	struct dvb_ringbuffer *old = &prefixes[ad].old;

	unsigned fill = dvb_ringbuffer_avail(buf);
	struct dvb_ringbuffer *mid = &prefixes[ad].middle;

	if (mid->data)
		fill += dvb_ringbuffer_avail(mid);
	return fill + (old->data ? dvb_ringbuffer_avail(old) : 0);
}

/* s->reading held. Never block against a tune, nor allocate with IRQs off.
 * Preserve the live ring's lock and wait queue. Only swap backing storage. */
static void pool_grow(struct axe_dmx *s, struct prefix *p)
{
	struct dvb_ringbuffer *buf = &s->dev.dvr_buffer;
	unsigned ad = s - streams;
	u32 epoch = READ_ONCE(tune_epoch[ad]);
	unsigned long flags;
	ktime_t start;
	u8 *mem = NULL;
	struct dvb_ringbuffer *target = &p->old;

	if (!READ_ONCE(extra_ring) || !buf->data || buf->size != RESERVE_BYTES ||
	    buf->error || s->dev.may_do_mmap ||
	    dvb_ringbuffer_avail(buf) < RESERVE_BYTES * 3 / 4 ||
	    (p->retry && time_before(jiffies, p->retry)))
		return;
	if (p->old.data) {
		if (p->middle.data || p->gap_bytes || p->epoch != epoch ||
		    pool_fill(ad, buf) < RESERVE_BYTES * 3 / 2)
			return;
		target = &p->middle;
	}
	if (!mutex_trylock(&s->dev.mutex)) {
		p->lock_busy++;
		return;
	}
	/* Concurrent readers must not budget the same available pages.
	 * On contention retry on the next read, without the denial cooldown. */
	if (!mutex_trylock(&pool_alloc_lock)) {
		p->lock_busy++;
		mutex_unlock(&s->dev.mutex);
		return;
	}
	start = ktime_get();
	p->retry = jiffies + HZ;
	if (atomic_add_unless(&loans, 1, POOL_LIMIT)) {
		if (si_mem_available() < POOL_PAGES(RESERVE_BYTES + POOL_FLOOR))
			p->low_mem++;
		else {
			mem = __vmalloc(RESERVE_BYTES, GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN);
			if (!mem)
				p->alloc_fail++;
			else if (si_mem_available() < POOL_PAGES(POOL_FLOOR)) {
				vfree(mem);
				mem = NULL;
				p->low_mem++;
			}
		}
		if (mem) {
			spin_lock_irqsave(&s->dev.lock, flags);
			if (epoch == READ_ONCE(tune_epoch[ad]) && !s->dev.exit &&
			    buf->data && buf->size == RESERVE_BYTES && !buf->error &&
			    dvb_ringbuffer_avail(buf) >= RESERVE_BYTES * 3 / 4 &&
			    !(buf->pread % 188) && !(buf->pwrite % 188)) {
				dvb_ringbuffer_init(target, buf->data, buf->size);
				target->pread = buf->pread;
				target->pwrite = buf->pwrite;
				if (target == &p->middle)
					p->second++;
				p->epoch = epoch;
				buf->data = mem;
				buf->pread = buf->pwrite = 0;
				p->grows++;
				mem = NULL;
			}
			spin_unlock_irqrestore(&s->dev.lock, flags);
			if (mem) {
				p->stale++;
				vfree(mem);
			}
		}
		if (!target->data)
			atomic_dec(&loans);
	} else
		p->limit_hits++;
	if (!target->data)
		p->denied++;
	mutex_unlock(&pool_alloc_lock);
	mutex_unlock(&s->dev.mutex);
	pool_time(p, start);
}

/* Prefer rotating drained segments. Leave 3840 packet slots for bursts. */
#define POOL_MOVE_AT (RESERVE_BYTES * 15 / 16)
/* Only the reader touches old. Keep the live ring's read cursor pinned
 * until the copy completes, so producers cannot overwrite the source. */
static void pool_move(struct prefix *p, struct dvb_ringbuffer *old,
		      struct dvb_ringbuffer *buf)
{
	unsigned n, pos, first;
	ktime_t start;

	if (READ_ONCE(buf->error) || dvb_ringbuffer_avail(buf) < POOL_MOVE_AT)
		return;
	n = min_t(unsigned, 532 * 188, dvb_ringbuffer_free(old));
	n -= n % 188;
	if (!n)
		return;
	start = ktime_get();
	pos = buf->pread;
	first = min_t(unsigned, n, buf->size - pos);
	dvb_ringbuffer_write(old, buf->data + pos, first);
	if (n > first)
		dvb_ringbuffer_write(old, buf->data, n - first);
	smp_store_release(&buf->pread, (pos + n) % RESERVE_BYTES);
	p->moved_pkts += n / 188;
	n = ktime_us_delta(ktime_get(), start);
	p->move_us += n;
	p->move_max_us = max(p->move_max_us, n);
}

static void pool_recycle(struct axe_dmx *s, struct prefix *p)
{
	struct dvb_ringbuffer *buf = &s->dev.dvr_buffer, *old = &p->old;
	unsigned long flags;
	struct dvb_ringbuffer *mid = &p->middle;

	if (mid->data) {
		if (!dvb_ringbuffer_avail(old)) {
			u8 *empty = old->data;

			spin_lock_irqsave(&s->dev.lock, flags);
			old->data = mid->data;
			old->pread = mid->pread;
			old->pwrite = mid->pwrite;
			mid->data = empty;
			mid->pread = mid->pwrite = 0;
			if (!p->gap_bytes && !buf->error &&
			    pool_fill(s - streams, buf) >= RESERVE_BYTES * 5 / 4 &&
			    dvb_ringbuffer_avail(buf)) {
				mid->data = buf->data;
				mid->pread = buf->pread;
				mid->pwrite = buf->pwrite;
				buf->data = empty;
				buf->pread = buf->pwrite = 0;
			}
			p->rotations++;
			spin_unlock_irqrestore(&s->dev.lock, flags);
			if (mid->data == empty)
				pool_release(p, mid);
		} else if (!p->gap_bytes && !READ_ONCE(buf->error) &&
			   dvb_ringbuffer_avail(buf) >= POOL_MOVE_AT) {
			/* Use existing middle space before moving older data. */
			if (dvb_ringbuffer_free(mid) < 532 * 188)
				pool_move(p, old, mid);
			pool_move(p, mid, buf);
		}
		return;
	}
	if (p->gap_bytes)
		return;

	if (!dvb_ringbuffer_avail(old)) {
		spin_lock_irqsave(&s->dev.lock, flags);
		if (!buf->error && dvb_ringbuffer_avail(buf) >= RESERVE_BYTES / 2) {
			u8 *empty = old->data;

			old->data = buf->data;
			old->pread = buf->pread;
			old->pwrite = buf->pwrite;
			buf->data = empty;
			buf->pread = buf->pwrite = 0;
			p->rotations++;
		}
		spin_unlock_irqrestore(&s->dev.lock, flags);
		return;
	}
	pool_move(p, old, buf);
}

static ssize_t pool_read(struct axe_dmx *s, struct file *file, char __user *dst,
			 size_t count, loff_t *pos)
{
	unsigned ad = s - streams;
	struct prefix *p = &prefixes[ad];
	struct dvb_ringbuffer *buf = &s->dev.dvr_buffer;
	ssize_t ret;

	if (!count)
		return 0;
	if ((p->old.data || p->gap_bytes) && p->epoch != READ_ONCE(tune_epoch[ad]))
		pool_drop(s);
	if (!p->old.data && p->gap_bytes) {
#ifdef __KERNEL__
		pr_notice("AXE DVR report ad=%u ms=%lld dropped_B=%u\n",
			  ad, ktime_to_ms(ktime_get()), p->gap_bytes);
#endif
		p->gap_bytes = 0;
		return -EOVERFLOW;
	}
	/* Flush only the failed writer. Don't append post-gap bytes to a
	 * pre-gap segment. Report the boundary after both prefixes drain. */
	if (p->old.data && READ_ONCE(buf->error) == -EOVERFLOW) {
		unsigned long flags;

		spin_lock_irqsave(&s->dev.lock, flags);
		if (buf->error == -EOVERFLOW) {
			unsigned fill = pool_fill(ad, buf);

			if (!p->error_fill)
				p->error_fill = fill;
			p->peak = max(p->peak, fill);
			p->gap_bytes += dvb_ringbuffer_avail(buf);
			p->recovered++;
			dvb_ringbuffer_flush(buf);
		}
		spin_unlock_irqrestore(&s->dev.lock, flags);
#ifdef __KERNEL__
		pr_notice("AXE DVR recover ad=%u ms=%lld recovered=%u pending_B=%u\n",
			  ad, ktime_to_ms(ktime_get()), p->recovered, p->gap_bytes);
#endif
	}
	if (!p->gap_bytes && !p->middle.data &&
	    (file->f_flags & (O_ACCMODE | O_NONBLOCK)) == (O_RDONLY | O_NONBLOCK))
		pool_grow(s, p);
	if (!p->old.data)
		return s->core->read(file, dst, count, pos);
	p->peak = max(p->peak, pool_fill(ad, buf));
	if (READ_ONCE(buf->error) && !p->error_fill)
		p->error_fill = pool_fill(ad, buf);
	count = min_t(size_t, count, dvb_ringbuffer_avail(&p->old));
	ret = dvb_ringbuffer_read_user(&p->old, dst, count);
	if (ret > 0)
		pool_recycle(s, p);
	if (!dvb_ringbuffer_avail(&p->old))
		pool_release(p, &p->old);
	return ret;
}

#ifdef __KERNEL__
static __poll_t pool_poll(struct file *file, poll_table *wait)
{
	struct axe_dmx *s = axe_dvr_stream(file);
	__poll_t mask = s->core->poll(file, wait);

	if ((file->f_flags & O_ACCMODE) == O_RDONLY &&
	    READ_ONCE(prefixes[s - streams].gap_bytes) &&
	    !READ_ONCE(prefixes[s - streams].old.data))
		mask |= EPOLLERR | EPOLLIN | EPOLLRDNORM;
	if ((file->f_flags & O_ACCMODE) == O_RDONLY &&
	    READ_ONCE(prefixes[s - streams].old.data))
		mask |= EPOLLIN | EPOLLRDNORM;
	return mask;
}

static long pool_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct axe_dmx *s = axe_dvr_stream(file);
	long rc;

	if (cmd != DMX_SET_BUFFER_SIZE)
		return s->core->unlocked_ioctl(file, cmd, arg);
	if (!mutex_trylock(&s->reading))
		return -EBUSY;
	rc = s->core->unlocked_ioctl(file, cmd, arg);
	if (!rc && arg != RESERVE_BYTES)
		pool_drop(s);
	mutex_unlock(&s->reading);
	return rc;
}

static int pool_report(char *buf, const struct kernel_param *kp)
{
	int n = sysfs_emit(buf, "extra_ring=%d loans=%d/%d floor_MiB=%u\n",
			   READ_ONCE(extra_ring), atomic_read(&loans), POOL_LIMIT, POOL_FLOOR >> 20);

	for (int i = 0; i < 4; i++) {
		struct prefix *p = &prefixes[i];
		n += sysfs_emit_at(buf, n, "budget ad=%d limit=%u low_mem=%u alloc_fail=%u stale=%u lock_busy=%u\n",
			i, p->limit_hits, p->low_mem, p->alloc_fail, p->stale, p->lock_busy);
		n += sysfs_emit_at(buf, n, "cascade ad=%d second=%u recovered=%u pending_B=%u\n",
			i, p->second, p->recovered, p->gap_bytes);
		n += sysfs_emit_at(buf, n, "ad=%d grows=%u frees=%u denied=%u combined_peak_B=%u alloc_free_us=%u max_us=%u\n",
			i, p->grows, p->frees, p->denied, p->peak, p->total_us, p->max_us);
		n += sysfs_emit_at(buf, n, "recycle ad=%d rotations=%u moved_pkts=%u move_us=%u move_max_us=%u first_error_B=%u\n",
			i, p->rotations, p->moved_pkts, p->move_us, p->move_max_us, p->error_fill);
	}
	return n;
}
static const struct kernel_param_ops pool_ops = { .get = pool_report };
module_param_cb(pool_stats, &pool_ops, NULL, 0400);
#endif
