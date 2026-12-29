#include <linux/delay.h>
#include <linux/sched/cputime.h>
#ifdef AXE_LAB_WDT
#include <asm/watchdog.h>
#endif
#include "rt-trial.h"

#define RT_RESET 0xfde30004
#define RT_VECTOR 0xfde30018
#define RT_ENTRY 0x14000000
static struct trial_guard guard_rt;
static struct sample last_rt;
static bool safe_stop;
static unsigned completed;
static unsigned sent, seen, answer, start_count, beat_ms;
static ktime_t release_time;
#define RT_REPLY (RT_BASE + 384)
#define RT_REQUEST (RT_BASE + 416)
#define RT_SRC (RT_BASE + SZ_256K)
#define RT_DST (RT_SRC + SZ_256K)
#define RT_WORDS (SZ_256K / sizeof(u32))
static u32 rt_ccr, sum_expected;

static int rt_entry_valid(void)
{
	/* Cut 2, contiguous LMI0, locked BART. No caller-supplied PC. */
	return RT_BASE == 0x78000000 && sizeof(rt_blob) == SZ_128K &&
	       !strcmp(rt_result, "PASS") && __pa(__va(RT_BASE)) == RT_BASE;
}

static int rt_stage(void)
{
	void *ram = __va(RT_BASE);
	u32 *src = __va(RT_SRC);

	sum_expected = 0;
	for (unsigned i = 0; i < RT_WORDS; i++) {
		src[i] = i + 1;
		sum_expected += src[i];
	}
	memset(__va(RT_DST), 0, SZ_256K);
	axe_rt_sync_v1(RT_SRC, 2 * SZ_256K, DMA_BIDIRECTIONAL);
	memcpy(ram, rt_blob, sizeof(rt_blob));
	axe_rt_sync_v1(RT_BASE, sizeof(rt_blob), DMA_BIDIRECTIONAL);
	return !memcmp(ram, rt_blob, sizeof(rt_blob));
}

static void rt_clear(void)
{
	memset(__va(RT_SRC), 0, 2 * SZ_256K);
	axe_rt_sync_v1(RT_SRC, 2 * SZ_256K, DMA_BIDIRECTIONAL);
	memset(__va(RT_BASE), 0, sizeof(rt_blob));
	axe_rt_sync_v1(RT_BASE, sizeof(rt_blob), DMA_BIDIRECTIONAL);
}

static int rt_install(void)
{
	if (!rt_ready())
		return 0;
	__raw_writel(RT_ENTRY, RT_VECTOR);
	return __raw_readl(RT_VECTOR) == RT_ENTRY;
}

static int rt_release(void)
{
	u32 v = __raw_readl(RT_RESET);
	if (__raw_readl(RT_VECTOR) != RT_ENTRY || v != 0xd)
		return 0;
	release_time = ktime_get();
	__raw_writel(v | BIT(1), RT_RESET);
	return __raw_readl(RT_RESET) == 0xf;
}

static struct sample rt_poll(void)
{
	struct sample *s = __va(RT_REPLY);
#ifdef AXE_QUICK_TEST
	/* Return on progress, keeping the old per-poll budget for slow replies. */
	ktime_t start = ktime_get();
	do {
		usleep_range(500, 750);
		axe_rt_sync_v1(RT_REPLY, 32, DMA_FROM_DEVICE);
		if (!sent ? READ_ONCE(s->count) != last_rt.count :
		    (READ_ONCE(*(u32 *)__va(RT_REPLY + 16)) == sent &&
		     READ_ONCE(*(u32 *)__va(RT_REPLY + 12)) != answer))
			break;
	} while (ktime_us_delta(ktime_get(), start) < 20000);
#else
	msleep(20);
	axe_rt_sync_v1(RT_REPLY, 32, DMA_FROM_DEVICE);
#endif
	last_rt = *s;
	return last_rt;
}

static int rt_hold(void)
{
	u32 v = __raw_readl(RT_RESET);
	if (v != 0xf && v != 0xd)
		return 0;
	__raw_writel(v & ~BIT(1), RT_RESET);
	if (__raw_readl(RT_RESET) != 0xd)
		return 0;
	msleep(20);
	return __raw_readl(RT_RESET) == 0xd;
}

static int rt_restore(void)
{
	if (__raw_readl(RT_VECTOR) != RT_ENTRY)
		return 0;
	__raw_writel(0, RT_VECTOR);
	return rt_ready();
}

#ifdef AXE_LAB_WDT
static int rt_wdt(void)
{
	return sh_wdt_read_csr() == (WTCSR_WT | WTCSR_CKS_2048 | WTCSR_TME)
		&& __raw_readb(0xffc0001c) == 1 && sh_wdt_read_cnt() < 64;
}
#endif

static void rt_send(unsigned value)
{
	sent = value;
	start_count = last_rt.count;
	WRITE_ONCE(*(u32 *)__va(RT_REQUEST), value);
	axe_rt_sync_v1(RT_REQUEST, 32, DMA_TO_DEVICE);
}

static unsigned rt_receive(void)
{
	rt_poll();
	seen = READ_ONCE(*(u32 *)__va(RT_REPLY + 16));
	answer = READ_ONCE(*(u32 *)__va(RT_REPLY + 12));
	return answer;
}

#include <linux/completion.h>

#define RT_JOB 0x005a0000u
static unsigned polls;
static enum outcome rt_command(unsigned command, unsigned expected, unsigned *elapsed)
{
	ktime_t begin = ktime_get();
	unsigned previous = answer;
	polls = 0;
	rt_send(command);
	do {
		if (!polls && (command >> 16) == (RT_JOB >> 16)) {
			unsigned initial = (expected ^ command) * 9 / 10;
			usleep_range(initial, initial + 150);
		} else
			usleep_range(100, 200);
		polls++;
#ifdef AXE_LONG_BATCH
		if (ktime_ms_delta(ktime_get(), begin) >= 500)
#else
		if (ktime_ms_delta(ktime_get(), release_time) >= 12000)
#endif
			return BENCH_TIMEOUT;
		axe_rt_sync_v1(RT_REPLY, 32, DMA_FROM_DEVICE);
		answer = READ_ONCE(*(u32 *)__va(RT_REPLY + 12));
	} while (previous == answer);
	seen = READ_ONCE(*(u32 *)__va(RT_REPLY + 16));
	if (elapsed)
		*elapsed = ktime_us_delta(ktime_get(), begin);
	last_rt = *(struct sample *)__va(RT_REPLY);
	rt_ccr = READ_ONCE(*(u32 *)__va(RT_REPLY + 20));
	if (seen != sent || answer != expected || last_rt.magic != 0x52543430 ||
	    last_rt.prr != 0xa3a0)
		return BAD_ANSWER;
	return BENCH_OK;
}

/* Only the rt-once thread touches the hardware. */
#ifdef AXE_LONG_BATCH
#define USER_JOBS 200000
#define REPORT_INTERVAL 4096
#else
#define USER_JOBS 769
#define REPORT_INTERVAL 384
#endif
static DECLARE_COMPLETION(submit);
static DECLARE_COMPLETION(finished);
static u8 packet_buf[128 * 184];
static unsigned packet_bytes;
static int job_status;
static atomic_t client = ATOMIC_INIT(0);
static DEFINE_MUTEX(job_lock);
#ifdef AXE_TIMING
/* Single outstanding job. Completions publish timestamps in both directions. */
static struct {
	ktime_t in, queued, picked, begin, reply, done, resumed, read, prev;
	unsigned gap, copyin, wake, prep, cmd, post, back, syscall, copyout, polls, n, last_polls;
} tmjob;
#endif
static bool session_closed;
#ifdef AXE_IDLE_TEST
/* Serialize the last admissible submission with the idle cutoff. */
static DEFINE_SPINLOCK(submit_gate);
#endif
static bool readable;
#ifdef AXE_BATCH
static bool accepting;
module_param_named(batch_ready, accepting, bool, 0400);
static unsigned int batch_reads;
module_param_named(batch_reads, batch_reads, uint, 0400);
#ifdef AXE_DEMAND
static bool requested;
module_param_named(requested, requested, bool, 0400);
#ifdef AXE_RESIDENT
static struct file *owner; /* job_lock: a stale release must not evict a new client */
static bool stopping;
module_param_named(stopping, stopping, bool, 0600);
#ifdef AXE_LAB_WDT
static bool wdt_fault;
module_param_named(wdt_fault, wdt_fault, bool, 0400);
#endif
#endif
#endif
#endif

static bool __maybe_unused valid_bytes(size_t n)
{
#ifdef AXE_BATCH
	return n == AXE_BATCH_BYTES;
#else
	return n == 32*184 || n == 64*184 || n == 128*184;
#endif
}

static int user_open(struct inode *inode, struct file *file)
{
	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
#ifdef AXE_BATCH
#ifdef AXE_DEMAND
	/* Only a privileged bidirectional client can request a session. */
	if ((file->f_mode & (FMODE_READ | FMODE_WRITE)) != (FMODE_READ | FMODE_WRITE))
		return -EPERM;
#ifdef AXE_RESIDENT
	mutex_lock(&job_lock);
	if (!READ_ONCE(accepting) || READ_ONCE(session_closed)) {
		WRITE_ONCE(requested, true);
		mutex_unlock(&job_lock);
		return -EAGAIN;
	}
	if (owner) {
		mutex_unlock(&job_lock);
		return -EBUSY;
	}
	owner = file;
	mutex_unlock(&job_lock);
	return 0;
#else
	WRITE_ONCE(requested, true);
#endif
#endif
	if (!READ_ONCE(accepting))
		return -EAGAIN;
#endif
	return atomic_cmpxchg(&client, 0, 1) ? -EBUSY : 0;
}

#ifdef AXE_ASYNC
#include "async.h"
#else
static ssize_t user_write(struct file *file, const char __user *p, size_t n, loff_t *pos)
{
	int rc = -EINVAL;
	if (!valid_bytes(n))
		return rc;
	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
	if (!mutex_trylock(&job_lock))
		return -EBUSY;
#ifdef AXE_RESIDENT
	if (file != owner) {
		WRITE_ONCE(requested, true);
		rc = -EPIPE;
		goto out;
	}
#endif
	if (READ_ONCE(session_closed) || packet_bytes) {
		rc = -EPIPE;
		goto out;
	}
#ifdef AXE_TIMING
	tmjob.in = ktime_get();
#endif
	if (copy_from_user(packet_buf, p, n)) {
		memzero_explicit(packet_buf, n);
		rc = -EFAULT;
		goto out;
	}
	packet_bytes = n;
	job_status = -EIO;
#ifdef AXE_IDLE_TEST
	spin_lock(&submit_gate);
	if (READ_ONCE(session_closed)) {
		spin_unlock(&submit_gate);
		rc = -EPIPE;
		goto out;
	}
#endif
#ifdef AXE_TIMING
	tmjob.queued = ktime_get();
#endif
	complete(&submit);
#ifdef AXE_IDLE_TEST
	spin_unlock(&submit_gate);
#endif
	if (!wait_for_completion_timeout(&finished, 4*HZ)) {
		WRITE_ONCE(session_closed, true);
		rc = -ETIMEDOUT;
	} else {
		rc = job_status ? job_status : (int)n;
		readable = rc > 0;
#ifdef AXE_TIMING
		tmjob.resumed = ktime_get();
#endif
	}
out:
	mutex_unlock(&job_lock);
	return rc;
}

static ssize_t user_read(struct file *file, char __user *p, size_t n, loff_t *pos)
{
	int rc = -EINVAL;
	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
	if (!mutex_trylock(&job_lock))
		return -EBUSY;
#ifdef AXE_RESIDENT
	if (file != owner) {
		mutex_unlock(&job_lock);
		return -EPIPE;
	}
#endif
	if (readable && n == packet_bytes && n) {
#ifdef AXE_TIMING
		tmjob.read = ktime_get();
#endif
		rc = copy_to_user(p, packet_buf, n) ? -EFAULT : (int)n;
		if (rc > 0) {
#ifdef AXE_TIMING
			ktime_t end = ktime_get();
			if (tmjob.prev)
				tmjob.gap += ktime_us_delta(tmjob.in, tmjob.prev);
			tmjob.copyin += ktime_us_delta(tmjob.queued, tmjob.in);
			tmjob.wake += ktime_us_delta(tmjob.picked, tmjob.queued);
			tmjob.prep += ktime_us_delta(tmjob.begin, tmjob.picked);
			tmjob.cmd += ktime_us_delta(tmjob.reply, tmjob.begin);
			tmjob.post += ktime_us_delta(tmjob.done, tmjob.reply);
			tmjob.back += ktime_us_delta(tmjob.resumed, tmjob.done);
			tmjob.syscall += ktime_us_delta(tmjob.read, tmjob.resumed);
			tmjob.copyout += ktime_us_delta(end, tmjob.read);
			tmjob.polls += tmjob.last_polls;
			if (++tmjob.n == 1024) {
				pr_notice("AXE RT timing us gap=%u in=%u wake=%u prep=%u cmd=%u post=%u back=%u syscall=%u out=%u polls/1024=%u\n",
					tmjob.gap/1024, tmjob.copyin/1024, tmjob.wake/1024,
					tmjob.prep/1024, tmjob.cmd/1024, tmjob.post/1024,
					tmjob.back/1024, tmjob.syscall/1024, tmjob.copyout/1024, tmjob.polls);
				memset(&tmjob, 0, sizeof(tmjob));
			}
			tmjob.prev = end;
#endif
#ifdef AXE_BATCH
			WRITE_ONCE(batch_reads, batch_reads + 1);
#endif
			readable = false;
			packet_bytes = 0;
		}
	}
	mutex_unlock(&job_lock);
	return rc;
}

#endif
#ifdef AXE_RESTART_TEST
static unsigned session_number = 1;

static int user_release(struct inode *inode, struct file *file)
{
#ifdef AXE_RESIDENT
	mutex_lock(&job_lock);
	if (file == owner && !packet_bytes) {
		discard_tickets();
		owner = NULL;
	}
	mutex_unlock(&job_lock);
#else
	atomic_set(&client, 2);
#endif
	return 0;
}

/* Caller holds rt_lock. State 2 blocks opens until the new RAM check passes. */
static bool can_restart(void)
{
#ifdef AXE_ASYNC
	if (atomic_read(&outstanding))
		return false;
#endif
#ifdef AXE_RESIDENT
#ifdef AXE_LAB_WDT
	if (wdt_fault)
		return false;
#endif
	return guard_rt.used && safe_stop && !READ_ONCE(stopping) &&
	       !strcmp(rt_result, "BENCH_OK") &&
#else
	return session_number < 3 && guard_rt.used && safe_stop &&
	       !strcmp(rt_result, "BENCH_OK") && atomic_read(&client) == 2 &&
#endif
	       READ_ONCE(session_closed) && !packet_bytes && !readable &&
#ifdef AXE_LAB_WDT
	       !(sh_wdt_read_csr() & WTCSR_TME) &&
#endif
	       rt_ready();
}

static void restart_session(void)
{
#ifdef AXE_TIMING
	memset(&tmjob, 0, sizeof(tmjob));
#endif
	reinit_completion(&submit);
	reinit_completion(&finished);
	memzero_explicit(packet_buf, sizeof(packet_buf));
	job_status = -EIO;
	last_rt = (struct sample){};
	completed = sent = seen = answer = start_count = beat_ms = 0;
	guard_rt.used = 0;
	safe_stop = false;
	WRITE_ONCE(session_closed, false);
#ifdef AXE_RESIDENT
	WRITE_ONCE(batch_reads, 0);
	pr_notice("AXE RT rearmed session=%u\n", ++session_number);
#else
	pr_notice("AXE RT rearmed session=%u/3\n", ++session_number);
#endif
	atomic_set_release(&client, 0);
}
#endif

static const struct proc_ops user_ops = {
#ifdef AXE_RESTART_TEST
	.proc_release = user_release,
#endif
	.proc_open = user_open,
#ifdef AXE_ASYNC
	.proc_ioctl = async_call,
#else
	.proc_write = user_write, .proc_read = user_read,
#endif
};

#ifdef AXE_TICKS
#define RT_TRACE (RT_DST + SZ_64K)
#ifdef AXE_RING
#include "ring.h"
#endif
static struct {
	u32 prev, n;
#ifdef AXE_RING
	u32 ready, peak, bins[4];
	u64 probe, slow;
#ifdef AXE_FEED
	u32 queued, picked;
	u64 queued_ticks, picked_ticks;
#endif
#endif
	u64 work, setup, output, idle;
	ktime_t start;
} trace_rt;

static void measure_ticks(u32 *t)
{
	ktime_t now = ktime_get();
	u32 state = t[4];
#ifdef AXE_RING
	state &= 3;
#endif
	if (!trace_rt.start) {
		pr_notice("AXE RT TMU2 state=%u count=%08x\n", state, t[3]);
		trace_rt.start = now;
	} else if (state == 1) {
#ifdef AXE_RING
		/* First job has no predecessor. Bin only first-read misses (25 MHz). */
		u32 ticks = t[4] >> RT_PROBE_SHIFT;
#ifdef AXE_FEED
		if (t[4] & RT_QUEUED) {
			trace_rt.queued++;
			trace_rt.queued_ticks += ticks;
		} else if (t[4] & RT_PICKED) {
			trace_rt.picked++;
			trace_rt.picked_ticks += ticks;
		}
#endif
		trace_rt.probe += ticks;
		trace_rt.peak = max(trace_rt.peak, ticks);
		if (t[4] & RT_PROBE_READY) {
			trace_rt.ready++;
		} else {
			trace_rt.bins[(ticks >= 2500) + (ticks >= 25000) + (ticks >= 125000)]++;
			if (ticks >= 125000)
				trace_rt.slow += ticks;
		}
#endif
		trace_rt.idle += trace_rt.prev - t[0];
		trace_rt.setup += t[0] - t[1];
		trace_rt.work += t[1] - t[2];
		trace_rt.output += t[2] - t[3];
		if (++trace_rt.n == 1024) {
			u64 sum = trace_rt.work + trace_rt.setup + trace_rt.output + trace_rt.idle;
#ifdef AXE_FEED
			pr_notice("AXE RT feed/1024 wake=%u ready=%u queued=%u picked=%u unseen=%u queued_ticks=%llu picked_ticks=%llu total_ticks=%llu\n",
				  READ_ONCE(submit_wake), trace_rt.ready, trace_rt.queued,
				  trace_rt.picked, 1024-trace_rt.ready-trace_rt.queued-trace_rt.picked,
				  trace_rt.queued_ticks, trace_rt.picked_ticks, trace_rt.probe);
#endif
#ifdef AXE_RING
			pr_notice("AXE RT probe/1024 ready=%u miss_lt100us_lt1ms_lt5ms_ge5ms=%u,%u,%u,%u ticks=%llu slow_ticks=%llu max_ticks=%u\n",
				  trace_rt.ready, trace_rt.bins[0], trace_rt.bins[1],
				  trace_rt.bins[2], trace_rt.bins[3], trace_rt.probe,
				  trace_rt.slow, trace_rt.peak);
#endif
			if (!trace_rt.work || !trace_rt.idle) {
				pr_notice("AXE RT TMU2 invalid counter work=%llu wait=%llu\n",
					  trace_rt.work, trace_rt.idle);
			} else {
				pr_notice("AXE RT ticks/1024 host_us=%lld work=%llu setup=%llu output=%llu wait=%llu active_permille=%llu\n",
				  ktime_us_delta(now, trace_rt.start), trace_rt.work, trace_rt.setup,
				  trace_rt.output, trace_rt.idle,
				  div64_u64((sum-trace_rt.idle)*1000, sum));
			}
			memset(&trace_rt, 0, sizeof(trace_rt));
			trace_rt.start = now;
		}
	}
	trace_rt.prev = t[3];
}
#endif

#ifdef AXE_RING
#include "ring-host.h"
#else
static enum outcome rt_user_jobs(void)
{
	u8 *src = __va(RT_SRC), *dst = __va(RT_DST);
	unsigned total = 0;
#ifdef AXE_ASYNC
	ktime_t prev = 0;
	unsigned gap = 0, queued = 0;
#endif
#ifdef AXE_RESIDENT
	for (unsigned j = 1; ; j++) {
		bool last = false;
#else
	for (unsigned j = 1; j <= USER_JOBS; j++) {
		bool last = j == USER_JOBS;
#endif
		unsigned bytes, cmd = RT_JOB | (j & 0xffffu), us;
		enum outcome rc;
#ifdef AXE_ASYNC
		struct async_job *q;
		u8 *packet_buf;
#endif
		if (!wait_for_completion_timeout(&submit, HZ)) {
#ifdef AXE_IDLE_TEST
			bool pending;
			spin_lock(&submit_gate);
			pending = try_wait_for_completion(&submit);
			if (!pending)
				WRITE_ONCE(session_closed, true);
			spin_unlock(&submit_gate);
			if (!pending) {
#ifndef AXE_DEMAND
				if (j == 1)
					return BENCH_TIMEOUT;
#endif
				pr_notice("AXE RT idle cutoff jobs=%u guards OK\n", j-1);
				return BENCH_OK;
			}
#else
			return BENCH_TIMEOUT;
#endif
		}
		if (READ_ONCE(session_closed))
			return BENCH_TIMEOUT;
#ifdef AXE_TIMING
		tmjob.picked = ktime_get();
#endif
#ifdef AXE_ASYNC
		mutex_lock(&job_lock);
		q = list_first_entry_or_null(&queue, struct async_job, link);
		if (q && !depth)
			account_wait(q->queued);
		if (q)
			list_del(&q->link);
		mutex_unlock(&job_lock);
		if (!q)
			return INVALID_REPLY;
		if (prev)
			gap += ktime_us_delta(ktime_get(), prev);
		packet_buf = q->data;
		bytes = AXE_BATCH_BYTES;
#else
		bytes = packet_bytes;
#endif
		if (!valid_bytes(bytes))
			return INVALID_REPLY;
		memcpy(src + 32, packet_buf, bytes);
		memset(dst, 0xa5, bytes + 64);
		axe_rt_sync_v1(RT_SRC, bytes + 64, DMA_TO_DEVICE);
		axe_rt_sync_v1(RT_DST, bytes + 64, DMA_BIDIRECTIONAL);
		WRITE_ONCE(*(u32 *)__va(RT_REQUEST + 4), bytes / 4);
		WRITE_ONCE(*(u32 *)__va(RT_REQUEST + 8), 0);
		axe_rt_sync_v1(RT_REQUEST, 32, DMA_TO_DEVICE);
#ifdef AXE_TIMING
		tmjob.begin = ktime_get();
#endif
		rc = rt_command(cmd, cmd ^ (bytes / 4), &us);
#ifdef AXE_TIMING
		tmjob.reply = ktime_get();
		tmjob.last_polls = polls;
#endif
		if (rc != BENCH_OK)
			return rc;
		if (READ_ONCE(*(u32 *)__va(RT_REPLY + 24)) -
		    (RT_ENTRY | 0x80000000u) >= 384 || rt_ccr != 0x80000105)
			return INVALID_REPLY;
		axe_rt_sync_v1(RT_DST, bytes + 64, DMA_FROM_DEVICE);
		axe_rt_sync_v1(RT_BASE + 98272, 32, DMA_FROM_DEVICE);
		axe_rt_sync_v1(RT_BASE + 131040, 32, DMA_FROM_DEVICE);
		if (memchr_inv(__va(RT_BASE + 98272), 0xa5, 32) ||
		    memchr_inv(__va(RT_BASE + 131040), 0xa5, 32) ||
		    memchr_inv(dst, 0xa5, 32) || memchr_inv(dst + 32 + bytes, 0xa5, 32))
			return BAD_DATA;
#ifdef AXE_TICKS
		axe_rt_sync_v1(RT_TRACE, 32, DMA_FROM_DEVICE);
		measure_ticks(__va(RT_TRACE));
#endif
		memcpy(packet_buf, dst + 32, bytes);
		total += us;
		job_status = 0;
#ifdef AXE_LONG_BATCH
		/* End between requests, leaving half the watchdog period for cleanup. */
#ifdef AXE_RESIDENT
		last = READ_ONCE(stopping);
#else
		last |= ktime_ms_delta(ktime_get(), release_time) >= 195000;
#endif
#ifdef AXE_LAB_WDT
		if (sh_wdt_read_cnt() >= 128 ||
		    sh_wdt_read_csr() != (WTCSR_WT | WTCSR_CKS_2048 | WTCSR_TME)) {
#ifdef AXE_RESIDENT
			WRITE_ONCE(wdt_fault, true);
#endif
			pr_notice("AXE RT bounded stop jobs=%u wdt=%u\n", j, (unsigned)sh_wdt_read_cnt());
			last = true;
		}
#endif
#endif
		if (last)
			WRITE_ONCE(session_closed, true);
#ifdef AXE_TIMING
		tmjob.done = ktime_get();
#endif
#ifdef AXE_ASYNC
		mutex_lock(&job_lock);
		queued += !list_empty(&queue);
		publish(q, 0);
		mutex_unlock(&job_lock);
		prev = ktime_get();
		if (!(j % 1024)) {
			pr_notice("AXE RT async depth=%u jobs=%u next_ready=%u/1024 gap_us=%u\n", depth, j, queued, gap/1024);
			queued = gap = 0;
		}
#else
		complete(&finished);
#endif
		if (j == 1 || !((j-1) % REPORT_INTERVAL)) {
			pr_notice("AXE RT user jobs=%u mean_us=%u guards OK\n", j, total / (j == 1 ? 1 : REPORT_INTERVAL));
			total = 0;
		}
		if (last)
			break;
	}
	return BENCH_OK;
}

#endif
static enum outcome rt_exchange(void)
{
	static const struct mailbox_io io = { rt_send, rt_receive };
	enum outcome res;
	beat_ms = ktime_ms_delta(ktime_get(), release_time);
	if (last_rt.prr != 0xa3a0)
		return WRONG_CORE;
	rt_ccr = READ_ONCE(*(u32 *)__va(RT_REPLY + 20));
	pr_notice("AXE RT CCR=%08x PASCR=%08x\n", rt_ccr, READ_ONCE(*(u32 *)__va(RT_REPLY + 28)));
	if ((READ_ONCE(*(u32 *)__va(RT_REPLY + 28)) & BIT(31)) ||
	    READ_ONCE(*(u32 *)__va(RT_REPLY + 24)) != (0xa0000000u | RT_ENTRY | 384))
		return INVALID_REPLY;
	if (rt_ccr != 0x80000000)
		return CACHE_ACTIVE;
	res = exchange_jobs(&io, &completed);
#ifdef AXE_QUICK_TEST
	pr_notice("AXE RT quick heartbeat_ms=%u mailbox_done_ms=%lld jobs=%u\n",
		  beat_ms, ktime_ms_delta(ktime_get(), release_time), completed);
#endif
	if (res != MAILBOX_OK)
		return res;
	res = rt_command(-4u, 0x80000100, NULL);
	pr_notice("AXE RT ICE enable CCR=%08x\n", rt_ccr);
	if (res != BENCH_OK)
		return res;
	res = rt_command(-6u, 0x80000101, NULL);
	pr_notice("AXE RT OCE enable CCR=%08x\n", rt_ccr);
	if (res != BENCH_OK)
		return res;
	WRITE_ONCE(*(u32 *)__va(RT_REQUEST + 12), 100);
	axe_rt_sync_v1(RT_REQUEST, 32, DMA_TO_DEVICE);
	res = rt_command(-7u, 100, NULL);
	if (res != BENCH_OK)
		return res;
	res = rt_command(-8u, 0x80000105, NULL);
	if (res != BENCH_OK)
		return res;
#ifdef AXE_BATCH
#ifdef AXE_ASYNC
	reset_control();
#endif
#ifdef AXE_DIRECT_IN
	/* Initialize before the first ioctl can write the input payload. */
	BUILD_BUG_ON(AXE_JOB_LIMIT > RING_SLOTS);
	mutex_lock(&job_lock);
	input_seq = 1;
#ifdef AXE_RETURN_TRACE
	memset(traces, 0, sizeof(traces));
#endif
	memset(__va(RT_SRC), 0, RING_SLOTS * RING_STRIDE);
	axe_rt_sync_v1(RT_SRC, RING_SLOTS * RING_STRIDE, DMA_TO_DEVICE);
	mutex_unlock(&job_lock);
	pr_notice("AXE RT direct input enabled\n");
#endif
	WRITE_ONCE(accepting, true);
#ifdef AXE_RESIDENT
	WRITE_ONCE(requested, false);
#endif
#endif
#ifdef AXE_TICKS
	memset(&trace_rt, 0, sizeof(trace_rt));
	memset(__va(RT_TRACE), 0, 32);
	axe_rt_sync_v1(RT_TRACE, 32, DMA_BIDIRECTIONAL);
#endif
#ifdef AXE_GAP_SAMPLE
	gap_start();
#endif
	res = rt_user_jobs();
#ifdef AXE_GAP_SAMPLE
	hrtimer_cancel(&gap_timer);
	gap_report();
#endif
#ifdef AXE_ASYNC
	close_queue();
#endif
#ifdef AXE_BATCH
	WRITE_ONCE(accepting, false);
#endif
	if (res != BENCH_OK)
		return res;
#if defined(AXE_TICKS) && !defined(AXE_RING)
	if (trace_rt.start) {
		u32 *t = __va(RT_TRACE);
		unsigned stop = sent ^ 1;
		WRITE_ONCE(*(u32 *)__va(RT_REQUEST + 8), 1);
		axe_rt_sync_v1(RT_REQUEST, 32, DMA_TO_DEVICE);
		res = rt_command(stop, stop ^ (AXE_BATCH_BYTES/4), NULL);
		if (res != BENCH_OK)
			return res;
		axe_rt_sync_v1(RT_TRACE, 32, DMA_FROM_DEVICE);
		pr_notice("AXE RT TMU2 end=%u\n", t[4]);
		if (t[4] != 3 && t[4] != 2)
			return INVALID_REPLY;
	}
#endif
	res = rt_command(-6u, 0x80000101, NULL);
	if (res != BENCH_OK)
		return res;
	res = rt_command(-5u, 0x80000000, NULL);
	pr_notice("AXE RT cache restore CCR=%08x\n", rt_ccr);
	return res == BENCH_OK && rt_ccr != 0x80000000 ? CACHE_ACTIVE : res;
}

static int rt_attempt(char *cmd, size_t n)
{
	static const struct trial ops = {
		rt_ready, rt_entry_valid, rt_stage, rt_install, rt_release,
		rt_poll, rt_hold, rt_restore, rt_clear,
#ifdef AXE_LAB_WDT
		rt_wdt,
#endif
		rt_exchange
	};
	static const char *const names[] = {
		"BLOCKED","STAGE_FAILED","VECTOR_FAILED","RELEASE_FAILED","TIMEOUT",
		"WRONG_CORE","HEARTBEAT","RESET_FAILED","RESTORE_FAILED","INVALID_REPLY","ALREADY_TRIED",
		"MAILBOX_OK","MAILBOX_TIMEOUT","BAD_ANSWER",
		"BENCH_OK","BENCH_TIMEOUT","BAD_DATA","CACHE_ACTIVE"
	};
	enum outcome res;
	if (!try_module_get(THIS_MODULE))
		return -EBUSY;
	res = run_trial(&ops, &guard_rt, cmd, n);
#ifdef AXE_BATCH
	if (guard_rt.used) {
		WRITE_ONCE(session_closed, true);
		mutex_lock(&job_lock);
#ifdef AXE_RESIDENT
		owner = NULL;
		readable = false;
		packet_bytes = 0;
#endif
		if (!readable)
			memzero_explicit(packet_buf, sizeof(packet_buf));
		mutex_unlock(&job_lock);
	}
#endif
	if (guard_rt.used && res != BENCH_OK)
		WRITE_ONCE(session_closed, true);
	if (!guard_rt.used) {
		module_put(THIS_MODULE);
		return -EBUSY;
	}
	rt_result = names[res];
	safe_stop = res != RESET_FAILED && res != RESTORE_FAILED && rt_ready();
	/* Keep this instance pinned if reset or vector restoration failed. */
	if (safe_stop)
		module_put(THIS_MODULE);
	pr_notice("AXE RT heartbeat_ms=%u last_job_beats=%u sent=%08x seen=%08x answer=%08x\n",
		  beat_ms, last_rt.count - start_count, sent, seen, answer);
	pr_notice("AXE RT %s prr=%08x count=%u jobs=%u/%u safe=%u\n", rt_result,
		  last_rt.prr, last_rt.count, completed, JOBS, safe_stop);
	return 0;
}
