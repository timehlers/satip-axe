/* SPDX-License-Identifier: GPL-2.0-only */
/* Stage 116: one reader per DVR. Never change the DVB core's shared fops.
 * A descriptor opened during device registration may still use the old
 * operations. Only flush after our own successful reader open. */
static struct axe_dmx *axe_dvr_stream(struct file *file)
{
	struct dvb_device *node = file->private_data;
	struct dmxdev *dev = node->priv;

	return container_of(dev, struct axe_dmx, dev);
}

#include "quad-pool.h"

static int axe_dvr_open(struct inode *inode, struct file *file)
{
	struct axe_dmx *s = axe_dvr_stream(file);
	int rc = s->core->open(inode, file);

	if (!rc && (file->f_flags & O_ACCMODE) == O_RDONLY)
		WRITE_ONCE(s->reader, true);
	return rc;
}

static int axe_dvr_release(struct inode *inode, struct file *file)
{
	struct axe_dmx *s = axe_dvr_stream(file);

	if ((file->f_flags & O_ACCMODE) == O_RDONLY) {
		mutex_lock(&s->reading);
		WRITE_ONCE(s->reader, false);
		pool_drop(s);
		mutex_unlock(&s->reading);
	}
	return s->core->release(inode, file);
}

static ssize_t axe_dvr_read(struct file *file, char __user *dst, size_t count,
			    loff_t *pos)
{
	struct axe_dmx *s = axe_dvr_stream(file);
	struct dvb_ringbuffer *buf = &s->dev.dvr_buffer;
	unsigned long flags;
	int pending = 0;
	ssize_t ret;

	if (mutex_lock_interruptible(&s->reading))
		return -ERESTARTSYS;
	/* The core flushes on overflow. A new error during read can escape
	 * this byte sample, but is still counted by the return code. */
	if (READ_ONCE(buf->error) == -EOVERFLOW) {
		spin_lock_irqsave(&s->dev.lock, flags);
		if (buf->data && !s->dev.may_do_mmap && buf->error == -EOVERFLOW)
			pending = dvb_ringbuffer_avail(buf);
		spin_unlock_irqrestore(&s->dev.lock, flags);
	}
	if (!prefixes[s - streams].old.data && prefixes[s - streams].gap_bytes)
		pending = prefixes[s - streams].gap_bytes;
	ret = pool_read(s, file, dst, count, pos);
	if (ret == -EOVERFLOW) {
		atomic_add(pending, &s->dvr_error_bytes);
		atomic_inc(&s->dvr_overflows);
	}
	mutex_unlock(&s->reading);
	return ret;
}

static void axe_dvr_install(struct axe_dmx *s)
{
	struct dvb_device *node = s->dev.dvr_dvbdev;

	mutex_init(&s->reading);
	s->core = node->fops;
	s->ops = *s->core;
	s->ops.open = axe_dvr_open;
	s->ops.release = axe_dvr_release;
	s->ops.poll = pool_poll;
	s->ops.unlocked_ioctl = pool_ioctl;
	s->ops.read = axe_dvr_read;
	smp_store_release(&node->fops, &s->ops);
}

/* delivery_lock already excludes the XP70 worker. Never wait here for a
 * reader: it might itself be waiting for packets from the next tune. */
static bool axe_dvr_flush_locked(int adapter, u32 epoch, const char *phase)
{
	struct axe_dmx *s = &streams[adapter];
	struct dmxdev *d = &s->dev;
	struct dvb_ringbuffer *buf = &d->dvr_buffer;
	const char *result = "read-busy";
	unsigned long flags;
	ssize_t bytes = 0;
	bool retry = false;

	if (!mutex_trylock(&s->reading)) {
		retry = true;
		goto report;
	}
	pool_drop(s);
	spin_lock_irqsave(&d->lock, flags);
	result = "no-reader";
	if (READ_ONCE(s->reader) && buf->data && !d->exit && !d->may_do_mmap) {
		bytes = dvb_ringbuffer_avail(buf);
		if (buf->error)
			result = "error";
		else if (bytes % 188) {
			retry = true;
			result = "partial";
		} else if (bytes) {
			dvb_ringbuffer_flush(buf);
			result = "flushed";
		} else
			result = "empty";
	}
	spin_unlock_irqrestore(&d->lock, flags);
	mutex_unlock(&s->reading);
report:
	pr_notice("AXE %s adapter=%d epoch=%u bytes=%zd result=%s\n",
		  phase, adapter, epoch, bytes, result);
	return retry;
}

static void axe_dvr_cut(int adapter, u32 epoch)
{
	struct dmxdev *d = &streams[adapter].dev;

	if (!mutex_trylock(&d->mutex)) {
		pr_notice("AXE DVR adapter=%d epoch=%u bytes=0 result=control-busy\n",
			  adapter, epoch);
		return;
	}
	axe_dvr_flush_locked(adapter, epoch, "DVR");
	mutex_unlock(&d->mutex);
}
