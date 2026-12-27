/* job_lock protects ownership, FIFO links and slot reuse. A timed-out
 * request remains pinned until the worker has stopped touching its data. */
#include <linux/kernel_stat.h>
#include "admission.h"
#ifdef AXE_RETURN_TRACE
#include "return-trace.h"
#endif
#ifdef AXE_DIRECT_IN
#include "ring.h"
static unsigned input_seq;
#ifdef AXE_FEED
static bool submit_wake;
module_param(submit_wake, bool, 0600);

/* The RT reads these words uncached. Never publish the token here. */
static void mark_feed(unsigned seq, unsigned word)
{
	unsigned long addr = RT_SRC + RING_OFFSET(seq);
	WRITE_ONCE(((u32 *)__va(addr))[word], seq);
	axe_rt_sync_v1(addr, 32, DMA_TO_DEVICE);
}
#endif
#endif
struct async_job {
#ifdef AXE_RETURN_TRACE
	ktime_t seen_at, notified;
#endif
#ifdef AXE_DIRECT_IN
	u32 sequence;
#endif
	ktime_t queued;
	struct list_head link;
	struct completion ready;
	bool used, abandoned, done;
	int status;
	u8 data[AXE_BATCH_BYTES];
};
static struct async_job slots[4];
static LIST_HEAD(queue);
static atomic_t outstanding = ATOMIC_INIT(0);
static unsigned int depth = 2;
#ifdef AXE_RING
static DECLARE_WAIT_QUEUE_HEAD(ring_wait);
static bool predictive = true;
module_param(predictive, bool, 0600);
#endif
/* depth=0: vary admission, never revoke a buffer already assigned. */
static struct {
	ktime_t start;
	u64 idle;
	unsigned quota, phase, jobs, wait, peak, third, busy;
} control;

static u64 idle_ns(void)
{
	unsigned long flags;
	u64 idle;
	local_irq_save(flags);
	idle = kcpustat_cpu(0).cpustat[CPUTIME_IDLE];
	local_irq_restore(flags);
	return idle;
}

static void reset_control(void)
{
	memset(&control, 0, sizeof(control));
#ifdef AXE_ASSIST
	control.quota = 7;
#else
	control.quota = 4;
#endif
	control.start = ktime_get();
	control.idle = idle_ns();
}

static void account_wait(ktime_t queued)
{
	ktime_t now = ktime_get();
	unsigned wait = ktime_us_delta(now, queued);
	s64 elapsed = ktime_ms_delta(now, control.start);
	unsigned pct, mean, old;
	u64 idle;

	control.jobs++;
	control.wait += wait;
	control.peak = max(control.peak, wait);
	if (elapsed < 1000)
		return;
	idle = idle_ns();
	pct = min_t(u64, 100, div_u64(idle - control.idle, (u32)elapsed * 10000));
	mean = control.wait / control.jobs;
	old = control.quota;
#ifdef AXE_ASSIST
	if (!depth)
		control.quota = assist_quota(old, pct);
#else
	if (control.third + control.busy >= 8)
		control.quota = next_quota(old, pct, mean);
#endif
	pr_notice("AXE RT auto idle=%u%% wait_us=%u peak=%u third=%u busy=%u quota=%u->%u/8\n",
		  pct, mean, control.peak, control.third, control.busy, old, control.quota);
	control.jobs = control.wait = control.peak = control.third = control.busy = 0;
	control.start = now;
	control.idle = idle;
}

static int set_depth(const char *s, const struct kernel_param *kp)
{
	unsigned int value;
	int rc = 0;
	if (kstrtouint(s, 10, &value) || value == 1 || value > ARRAY_SIZE(slots))
		return -EINVAL;
	if (!mutex_trylock(&rt_lock))
		return -EBUSY;
	if (atomic_read(&outstanding))
		rc = -EBUSY;
	else
		depth = value;
	mutex_unlock(&rt_lock);
	return rc;
}

static const struct kernel_param_ops depth_ops = {
	.set = set_depth, .get = param_get_uint,
};
module_param_cb(depth, &depth_ops, &depth, 0600);

static void recycle(struct async_job *q)
{
	memzero_explicit(q->data, sizeof(q->data));
	q->used = false;
	atomic_dec(&outstanding);
}

static void publish(struct async_job *q, int status)
{
	if (q->abandoned) {
		recycle(q);
		return;
	}
	q->status = status;
	q->done = true;
#ifdef AXE_RETURN_TRACE
	q->notified = ktime_get();
#endif
	complete(&q->ready);
}

static void close_queue(void)
{
	mutex_lock(&job_lock);
	WRITE_ONCE(session_closed, true);
	owner = NULL;
	INIT_LIST_HEAD(&queue);
	for (int i = 0; i < ARRAY_SIZE(slots); i++)
		if (slots[i].used && !slots[i].done)
			publish(&slots[i], -EPIPE);
	mutex_unlock(&job_lock);
}

static long async_call(struct file *file, unsigned cmd, unsigned long arg)
{
	struct async_job *q = NULL;
	unsigned limit = depth ? depth : 3;
	void __user *p = (void __user *)arg;
	int rc = -EPIPE;
#ifdef AXE_RETURN_TRACE
	ktime_t entry = ktime_get(), submitted = 0, resumed = 0, locked = 0, copied = 0;
#endif

	if (cmd != AXE_CALL)
		return -ENOTTY;
	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
#ifdef AXE_GAP_SAMPLE
	gap_stop_current();
#endif
	mutex_lock(&job_lock);
	if (owner != file || !READ_ONCE(accepting) || READ_ONCE(session_closed)) {
		WRITE_ONCE(requested, true);
		goto out;
	}
	unsigned quota = control.quota;
	if (!depth && atomic_read(&outstanding) >= 2 &&
	    (atomic_read(&outstanding) >= limit ||
	     (atomic_read(&outstanding) == 2 && !admit_third(quota, &control.phase)))) {
		control.busy++;
		rc = -EBUSY;
		goto out;
	}
	for (int i = 0; i < limit; i++)
		if (!slots[i].used) {
			q = &slots[i];
			break;
		}
	if (!q) {
		rc = -EBUSY;
		goto out;
	}
	q->used = true;
	q->done = q->abandoned = false;
	atomic_inc(&outstanding);
	init_completion(&q->ready);
#ifdef AXE_DIRECT_IN
	/* job_lock serializes reservations. Outstanding includes queued jobs,
	 * jobs in the ring and replies not yet returned to their callers. */
	if (input_seq >= RING_ERROR)
		goto release;
	q->sequence = input_seq;
	if (copy_from_user(__va(RT_SRC + RING_OFFSET(input_seq) + 32), p, AXE_BATCH_BYTES)) {
#else
	if (copy_from_user(q->data, p, sizeof(q->data))) {
#endif
		rc = -EFAULT;
		goto release;
	}
	spin_lock(&submit_gate);
	if (READ_ONCE(session_closed)) {
		spin_unlock(&submit_gate);
		goto release;
	}
	if (!depth) {
		q->queued = ktime_get();
		if (atomic_read(&outstanding) == 3)
			control.third++;
	}
#ifdef AXE_DIRECT_IN
	input_seq++;
#endif
	list_add_tail(&q->link, &queue);
#ifdef AXE_RETURN_TRACE
	submitted = ktime_get();
#endif
#ifdef AXE_FEED
	mark_feed(q->sequence, 1);
#endif
	complete(&submit);
	spin_unlock(&submit_gate);
	mutex_unlock(&job_lock);
#ifdef AXE_RING
	if (READ_ONCE(predictive)
#ifdef AXE_FEED
	    || READ_ONCE(submit_wake)
#endif
	   )
		wake_up(&ring_wait);
#endif
	wait_for_completion_timeout(&q->ready, 4*HZ);
#ifdef AXE_RETURN_TRACE
	resumed = ktime_get();
#endif
	mutex_lock(&job_lock);
	if (!q->done) {
		q->abandoned = true;
		WRITE_ONCE(session_closed, true);
		rc = -ETIMEDOUT;
		goto out;
	}
	rc = q->status;
	if (!rc) {
#ifdef AXE_RETURN_TRACE
		locked = ktime_get();
#endif
		if (copy_to_user(p, q->data, sizeof(q->data)))
			rc = -EFAULT;
		else
			WRITE_ONCE(batch_reads, batch_reads + 1);
#ifdef AXE_RETURN_TRACE
		copied = ktime_get();
#endif
	}
release:
	recycle(q);
out:
#ifdef AXE_RETURN_TRACE
	trace_return(entry, submitted, rc ? 0 : q->seen_at, rc ? 0 : q->notified,
		     resumed, locked, copied, !rc);
#endif
	mutex_unlock(&job_lock);
	return rc;
}
