#pragma once
#include <dvbcsa/dvbcsa.h>

#ifdef __cplusplus
extern "C" {
#endif

/* AXE extension. One serialized owner per queue, no background thread.
 * The owner must drain before cancelling, forking or releasing buffers.
 * Allocation failure: use dvbcsa_bs_decrypt instead. */
typedef struct dvbcsa_bs_queue_s dvbcsa_bs_queue_t;
dvbcsa_bs_queue_t *dvbcsa_bs_queue_alloc(void);

/* Snapshot under the caller's key lock. No I/O. May change between
 * submissions. Flush clears the snapshot, so set it again afterwards. */
void dvbcsa_bs_queue_set_key(dvbcsa_bs_queue_t *, const dvbcsa_bs_key_t *);

/* One NULL-terminated batch of up to dvbcsa_bs_batch_size() TS payloads,
 * maxlen 184. Descriptors may be reused on return. Keep payloads disjoint
 * and untouched until flush. Submission can retire older work under
 * pressure, or finish locally. Returns 0 or EINVAL (nothing submitted). */
int dvbcsa_bs_queue_submit(dvbcsa_bs_queue_t *, const struct dvbcsa_bs_batch_s *);
/* Counted contiguous range, no sentinel required. Splits into batches.
 * Invalid input is rejected before the first submission. */
int dvbcsa_bs_queue_submit_many(dvbcsa_bs_queue_t *, const struct dvbcsa_bs_batch_s *,
                                unsigned count);

/* One nonblocking collection pass. Returns the number still outstanding.
 * Flush waits for all results, recovering failures using the saved key.
 * Free also flushes. */
unsigned dvbcsa_bs_queue_poll(dvbcsa_bs_queue_t *);
void dvbcsa_bs_queue_flush(dvbcsa_bs_queue_t *);
void dvbcsa_bs_queue_free(dvbcsa_bs_queue_t *);

#ifdef __cplusplus
}
#endif
