/* job_lock protects ownership, FIFO links and slot reuse. A timed-out
 * request remains pinned until the worker has stopped touching its data. */
#include <linux/kernel_stat.h>
#include "admission.h"
#include "ring.h"
#include "ticket-abi.h"

static unsigned ticket_last;
module_param(ticket_last, uint, 0444);
static unsigned input_seq;
static bool submit_wake;
module_param(submit_wake, bool, 0600);

/* The RT reads these words uncached. Never publish the token here. */
static void mark_feed(unsigned seq, unsigned word)
{
	unsigned long addr = RT_SRC + RING_OFFSET(seq);
	WRITE_ONCE(((u32 *)__va(addr))[word], seq);
	axe_rt_sync_v1(addr, 32, DMA_TO_DEVICE);
}
struct async_job {
	unsigned ticket;
	u32 sequence;
	ktime_t queued;
	struct list_head link;
	struct completion ready;
	bool used, abandoned, done;
	int status;
	u8 data[AXE_BATCH_BYTES];
};
#define AXE_JOB_LIMIT 4u
/* The worker copies each completed DMA reply into q->data. Keep up
 * to four extra published results without extending the DMA ring. */
static struct async_job slots[2 * AXE_JOB_LIMIT];
static LIST_HEAD(queue);
static atomic_t outstanding = ATOMIC_INIT(0);
static unsigned int depth = 2;

static DECLARE_WAIT_QUEUE_HEAD(ring_wait);
static bool predictive = true;
module_param(predictive, bool, 0600);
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
	control.quota = 7;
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
	if (!depth)
		control.quota = assist_quota(old, pct);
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
	if (kstrtouint(s, 10, &value) || value == 1 || value > AXE_JOB_LIMIT)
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
	q->ticket = 0;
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
	complete(&q->ready);
}

/* job_lock held. A waiter has already detached its ticket. */
static void discard_tickets(void)
{
	for (unsigned i = 0; i < ARRAY_SIZE(slots); ++i) {
		struct async_job *q = &slots[i];

		if (!q->ticket)
			continue;
		q->ticket = 0;
		if (q->done)
			recycle(q);
		else
			q->abandoned = true;
	}
}
static void close_queue(void)
{
	mutex_lock(&job_lock);
	discard_tickets();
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
	unsigned ticket = 0;
	bool collect = cmd == AXE_WAIT || cmd == AXE_TRY;
	unsigned limit = depth ? depth : (cmd == AXE_ENQUEUE_ONE ? AXE_JOB_LIMIT : 3);
	void __user *p = (void __user *)arg;
	int rc = -EPIPE;

	if (cmd != AXE_CALL && cmd != AXE_ENQUEUE_ONE && !collect)
		return -ENOTTY;
	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
	if (collect && get_user(ticket, (unsigned __user *)p))
		return -EFAULT;
	mutex_lock(&job_lock);
	if (owner != file || !READ_ONCE(accepting) || READ_ONCE(session_closed)) {
		WRITE_ONCE(requested, true);
		goto out;
	}
	if (collect) {
		for (unsigned i = 0; ticket && i < ARRAY_SIZE(slots); ++i)
			if (slots[i].ticket == ticket) {
				q = &slots[i];
				break;
			}
		if (!q) {
			rc = -ENOENT;
			goto out;
		}
		if (cmd == AXE_TRY && !q->done) {
			rc = -EAGAIN;
			goto out;
		}
		q->ticket = 0;
		if (q->done)
			goto deliver;
		goto wait_job;
	}
	if (cmd == AXE_ENQUEUE_ONE && ticket_last >= (INT_MAX >> 2)) {
		rc = -EOVERFLOW;
		goto out;
	}
	unsigned quota = control.quota;
	unsigned occupied = atomic_read(&outstanding);
	/* Published results own RAM only. Check the actual DMA index
	 * before writing input, including mixed CALL and ticket users. */
	for (unsigned i = 0; i < ARRAY_SIZE(slots); ++i) {
		if (!slots[i].used)
			continue;
		if (slots[i].done)
			--occupied;
		else if (RING_OFFSET(slots[i].sequence) == RING_OFFSET(input_seq)) {
			rc = -EBUSY;
			goto out;
		}
	}
	if (occupied >= limit || (!depth && occupied == 2 &&
				  !admit_third(quota, &control.phase))) {
		control.busy++;
		rc = -EBUSY;
		goto out;
	}
	for (int i = 0; i < ARRAY_SIZE(slots); i++)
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
	/* job_lock serializes reservations. Outstanding also includes replies
	 * not yet returned to their callers, even when lending a credit. */
	if (input_seq >= RING_ERROR)
		goto release;
	q->sequence = input_seq;
	if (copy_from_user(__va(RT_SRC + RING_OFFSET(input_seq) + 32), p, AXE_BATCH_BYTES)) {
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
		if (occupied == 2)
			control.third++;
	}
	input_seq++;
	list_add_tail(&q->link, &queue);
	mark_feed(q->sequence, 1);
	complete(&submit);
	spin_unlock(&submit_gate);
	if (cmd == AXE_ENQUEUE_ONE) {
		q->ticket = ++ticket_last;
		rc = (q->ticket << 2) | 1;
		mutex_unlock(&job_lock);
		if (READ_ONCE(predictive) || READ_ONCE(submit_wake))
			wake_up(&ring_wait);
		return rc;
	}
wait_job:
	mutex_unlock(&job_lock);
	if (READ_ONCE(predictive) || READ_ONCE(submit_wake))
		wake_up(&ring_wait);
	wait_for_completion_timeout(&q->ready, 4*HZ);
	mutex_lock(&job_lock);
	if (!q->done) {
		q->abandoned = true;
		WRITE_ONCE(session_closed, true);
		rc = -ETIMEDOUT;
		goto out;
	}
deliver:
	rc = q->status;
	if (!rc) {
		if (copy_to_user(p, q->data, sizeof(q->data)))
			rc = -EFAULT;
		else
			WRITE_ONCE(batch_reads, batch_reads + 1);
	}
	if (!rc && collect)
		rc = 1;
release:
	recycle(q);
out:
	mutex_unlock(&job_lock);
	return rc;
}
