#include "ring.h"
#ifdef AXE_FEED
static bool feed_sleep(void)
{
	DEFINE_WAIT(wait);
	ktime_t delay = ns_to_ktime(150000);

	/* Register first, then recheck: a submit cannot fall between them. */
	prepare_to_wait(&ring_wait, &wait, TASK_UNINTERRUPTIBLE);
	if (!completion_done(&submit))
		schedule_hrtimeout_range(&delay, 150000, HRTIMER_MODE_REL);
	finish_wait(&ring_wait, &wait);
	return completion_done(&submit);
}
#endif

static enum outcome stop_ring(unsigned seq)
{
	u32 *p = __va(RT_SRC + RING_OFFSET(seq));
	ktime_t start = ktime_get();
	u32 *r = __va(RT_REPLY);
	u32 *t = __va(RT_TRACE);

	WRITE_ONCE(*p, RING_STOP);
	axe_rt_sync_v1(RT_SRC + RING_OFFSET(seq), 32, DMA_TO_DEVICE);
	do {
		usleep_range(100, 200);
		if (ktime_ms_delta(ktime_get(), start) >= 500)
			return BENCH_TIMEOUT;
		axe_rt_sync_v1(RT_REPLY, 32, DMA_FROM_DEVICE);
	} while (READ_ONCE(r[3]) == answer);
	answer = r[3];
	seen = r[4];
	last_rt = *(struct sample *)r;
	axe_rt_sync_v1(RT_TRACE, 32, DMA_FROM_DEVICE);
	axe_rt_sync_v1(RT_BASE + 98272, 32, DMA_FROM_DEVICE);
	axe_rt_sync_v1(RT_BASE + 131040, 32, DMA_FROM_DEVICE);
	if (memchr_inv(__va(RT_BASE + 98272), 0xa5, 32) ||
	    memchr_inv(__va(RT_BASE + 131040), 0xa5, 32))
		return BAD_DATA;
	pr_notice("AXE RT ring jobs=%u TMU2 end=%u\n", seq-1, t[4]);
	if (seen != RING_CMD || answer != (RING_CMD ^ (AXE_BATCH_BYTES/4)) ||
	    r[0] != 0x52543430 || r[1] != 0xa3a0 || r[5] != 0x80000105 ||
	    r[6] - (RT_ENTRY | 0x80000000u) >= 384 || (t[4] != 2 && t[4] != 3))
		return INVALID_REPLY;
	return BENCH_OK;
}

static enum outcome rt_user_jobs(void)
{
	struct async_job *pending[RING_SLOTS];
	u32 put = 1, get = 1, ready = 0;
	ktime_t since = 0;
	ktime_t submitted[RING_SLOTS], earliest = 0, last_empty = 0;
	unsigned checks = 0, sleeps = 0, wakes = 0;
	bool started = false, drain = false;
	const unsigned size = RING_SLOTS * RING_STRIDE;

	BUILD_BUG_ON(AXE_BATCH_BYTES + 64 > RING_STRIDE || size > SZ_64K);
#ifndef AXE_DIRECT_IN
	memset(__va(RT_SRC), 0, size);
	axe_rt_sync_v1(RT_SRC, size, DMA_TO_DEVICE);
#endif
	for (;;) {
		u32 off, *r;
		struct async_job *q;
		bool have;
		if (READ_ONCE(session_closed))
			return BENCH_TIMEOUT;
#ifdef AXE_LAB_WDT
		if (sh_wdt_read_cnt() >= 128 ||
		    sh_wdt_read_csr() != (WTCSR_WT | WTCSR_CKS_2048 | WTCSR_TME)) {
			WRITE_ONCE(wdt_fault, true);
			drain = true;
		}
#endif
		drain |= READ_ONCE(stopping) || put >= RING_ERROR;
		if (drain && put == get)
			break;
		have = !drain && put-get < RING_SLOTS && try_wait_for_completion(&submit);
		if (!have && put == get) {
			have = wait_for_completion_timeout(&submit, HZ);
			if (!have) {
				spin_lock(&submit_gate);
				have = try_wait_for_completion(&submit);
				if (!have)
					WRITE_ONCE(session_closed, true);
				spin_unlock(&submit_gate);
				if (!have)
					break;
			}
		}
		if (have) {
			off = RING_OFFSET(put);
			mutex_lock(&job_lock);
			q = list_first_entry_or_null(&queue, struct async_job, link);
			if (q) {
				list_del(&q->link);
#ifdef AXE_FEED
				mark_feed(q->sequence, 2);
#endif
				if (!depth)
					account_wait(q->queued);
			}
			mutex_unlock(&job_lock);
			if (!q) {
				pr_err("AXE RT empty queue put=%u get=%u\n", put, get);
				return INVALID_REPLY;
			}
			pending[off/RING_STRIDE] = q;
			r = __va(RT_DST + off);
			memset(r, 0xa5, AXE_BATCH_BYTES + 64);
			r[0] = 0;
			axe_rt_sync_v1(RT_DST + off, AXE_BATCH_BYTES + 64, DMA_BIDIRECTIONAL);
#ifdef AXE_DIRECT_IN
			if (q->sequence != put) {
				pr_err("AXE RT sequence put=%u get=%u actual=%u\n", put, get, q->sequence);
				return INVALID_REPLY;
			}
#else
			memcpy(__va(RT_SRC + off + 32), q->data, AXE_BATCH_BYTES);
#endif
			axe_rt_sync_v1(RT_SRC + off + 32, AXE_BATCH_BYTES, DMA_TO_DEVICE);
			submitted[off/RING_STRIDE] = ktime_get();
			WRITE_ONCE(*(u32 *)__va(RT_SRC + off), put);
			axe_rt_sync_v1(RT_SRC + off, 32, DMA_TO_DEVICE);
			if (!started) {
				WRITE_ONCE(*(u32 *)__va(RT_REQUEST + 4), AXE_BATCH_BYTES/4);
				WRITE_ONCE(*(u32 *)__va(RT_REQUEST + 8), 2);
				rt_send(RING_CMD);
				started = true;
			}
			if (put == get) {
				since = ktime_get();
				earliest = since;
			}
			put++;
			continue;
		}
		off = RING_OFFSET(get);
		r = __va(RT_DST + off);
		/* A queued job may already be running. Never start a fresh full
		 * delay just because the previous reply was collected late. */
		if (READ_ONCE(predictive) && !drain) {
			ktime_t start = max(earliest, submitted[off/RING_STRIDE]);
			s64 left = 1500 - ktime_us_delta(ktime_get(), start);
			if (left > 60) {
				sleeps++;
				if (put-get == RING_SLOTS)
					usleep_range(left, left+40);
				else if (!wait_event_hrtimeout(ring_wait, completion_done(&submit),
							       ns_to_ktime(left*1000))) {
					wakes++;
					continue;
				}
			}
		}
		ktime_t probe = ktime_get();
		checks++;
		axe_rt_sync_v1(RT_DST + off, 32, DMA_FROM_DEVICE);
		if (!READ_ONCE(r[0])) {
			last_empty = probe;
			if (ktime_ms_delta(ktime_get(), since) >= 500)
				return BENCH_TIMEOUT;
			if (READ_ONCE(predictive))
				usleep_range(90, 150);
#ifdef AXE_FEED
			else if (READ_ONCE(submit_wake) && !drain && put-get < RING_SLOTS) {
				sleeps++;
				wakes += feed_sleep();
			}
#endif
			else
				usleep_range(150, 300);
			continue;
		}
#ifdef AXE_RETURN_TRACE
		pending[off/RING_STRIDE]->seen_at = ktime_get();
#endif
		/* Last negative probe bounds when the successor could start.
		 * Without one, use the measured minimum typical service time
		 * conservatively and never project beyond this observation. */
		earliest = last_empty ? last_empty :
			min(probe, ktime_add_us(max(earliest, submitted[off/RING_STRIDE]), 1500));
		last_empty = 0;
		if (r[0] != get || r[6] != ~get || r[7] != 0xa5a5a5a5) {
			pr_err("AXE RT header put=%u get=%u token=%08x inverse=%08x guard=%08x\n",
			       put, get, r[0], r[6], r[7]);
			return INVALID_REPLY;
		}
		axe_rt_sync_v1(RT_DST + off + 32, AXE_BATCH_BYTES + 32, DMA_FROM_DEVICE);
		if (memchr_inv((u8 *)r + 32 + AXE_BATCH_BYTES, 0xa5, 32))
			return BAD_DATA;
		measure_ticks(r+1);
		q = pending[off/RING_STRIDE];
		memcpy(q->data, r+8, AXE_BATCH_BYTES);
		mutex_lock(&job_lock);
		publish(q, 0);
		mutex_unlock(&job_lock);
		ready += put-get > 1;
		if (!(get % 1024)) {
			pr_notice("AXE RT ring depth=%u jobs=%u pipelined=%u/1024 predict=%u checks=%u sleeps=%u wakes=%u\n",
				  depth, get, ready, READ_ONCE(predictive), checks, sleeps, wakes);
			checks = sleeps = wakes = 0;
			ready = 0;
		}
		get++;
		since = ktime_get();
	}
	return started ? stop_ring(get) : BENCH_OK;
}
