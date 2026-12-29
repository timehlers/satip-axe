#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include "rt-batch.h"
#include "batch-copy.h"
#include "dvbcsa_queue.h"
#include <stdlib.h>

void axe_host_decrypt(const struct dvbcsa_bs_key_s *,
                      const struct dvbcsa_bs_batch_s *, unsigned);

static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static int fd = -1;
static uint64_t retry_ms;
static unsigned users;
static int stale;
_Thread_local unsigned axe_rt_done;

static int acquire_device(void)
{
    pthread_mutex_lock(&gate);
    int current = -1;
    if (stale) goto done;
    if (fd < 0) {
        struct timespec t;
        if (clock_gettime(CLOCK_MONOTONIC, &t)) goto done;
        uint64_t ms = (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
        if (ms < retry_ms) goto done;
        retry_ms = ms + 1000;
        fd = open("/proc/" AXE_BATCH_NODE, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) goto done;
    }
    /* A CALL or an outstanding ticket pins this file until collection. */
    current = fd;
    users++;
done:
    pthread_mutex_unlock(&gate);
    return current;
}

static void release_device(int failed)
{
    pthread_mutex_lock(&gate);
    if (failed) stale = 1;
    if (!--users && stale) {
        close(fd);
        fd = -1;
        stale = 0;
    }
    pthread_mutex_unlock(&gate);
}

static void clear_key(dvbcsa_bs_key_t *k)
{
    volatile unsigned char *p = (volatile unsigned char *)k;
    for (unsigned i = 0; i < sizeof(*k); ++i) p[i] = 0;
}

static int batch_size(const struct dvbcsa_bs_batch_s *p)
{
    for (int i = 0; i <= 32; ++i) {
        if (!p[i].data) return i;
        if (p[i].len > 184) break;
    }
    return -1;
}

static int has_payload(const struct dvbcsa_bs_batch_s *p, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        if (p[i].len) return 1;
    return 0;
}

static void pack(struct axe_batch *b, const dvbcsa_bs_key_t *key,
                 const struct dvbcsa_bs_batch_s *p, unsigned n)
{
    b->key = *key;
    for (unsigned i = 0; i < n; ++i) {
        b->len[i] = p[i].len;
        fill_slot(b->data[i], p[i].data, p[i].len);
    }
    if (n < 32) {
        memset(b->len+n, 0, 32-n);
        memset(b->data+n, 0, (32-n)*184);
    }
}

static void commit(const struct axe_batch *b, const struct dvbcsa_bs_batch_s *p, unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        payload_copy(p[i].data, b->data[i], p[i].len);
    ++axe_rt_done;
}

void dvbcsa_bs_decrypt(const struct dvbcsa_bs_key_s *key,
                       const struct dvbcsa_bs_batch_s *p, unsigned maxlen)
{
    int saved = errno;
    int n = maxlen == 184 ? batch_size(p) : 0;
    if (n > 0) {
        if (!has_payload(p, n)) return;
        int cancel;
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel)) goto host;
        int current = acquire_device();
        if (current < 0) {
            pthread_setcancelstate(cancel, NULL);
            goto host;
        }
        struct axe_batch b;
        pack(&b, key, p, n);
        int ok = ioctl(current, AXE_CALL, &b) == 0;
        release_device(!ok && errno != EBUSY);
        if (ok) commit(&b, p, n);
        clear_key(&b.key);
        pthread_setcancelstate(cancel, NULL);
        errno = saved;
        if (ok) return;
    }
host:
    errno = saved;
    axe_host_decrypt(key, p, maxlen);
}

enum { WINDOW = 4 };
struct pending {
    unsigned id, count;
    int dev;
    dvbcsa_bs_key_t key;
    struct dvbcsa_bs_batch_s dst[33];
};
struct dvbcsa_bs_queue_s {
    struct pending jobs[WINDOW];
    struct pending *order[WINDOW];
    unsigned count;
    int keyed;
    dvbcsa_bs_key_t key;
    struct axe_batch stage;
};

dvbcsa_bs_queue_t *dvbcsa_bs_queue_alloc(void)
{
    return calloc(1, sizeof(dvbcsa_bs_queue_t));
}

void dvbcsa_bs_queue_set_key(dvbcsa_bs_queue_t *q, const dvbcsa_bs_key_t *key)
{
    q->key = *key;
    q->keyed = 1;
}

static int collect(dvbcsa_bs_queue_t *q, unsigned pos, int probe)
{
    struct pending *job = q->order[pos];
    memcpy(&q->stage, &job->id, sizeof(job->id));
    int rc = ioctl(job->dev, probe ? AXE_TRY : AXE_WAIT, &q->stage);
    if (probe && rc < 0 && errno == EAGAIN) return 0;
    release_device(rc != 1);
    if (rc == 1) commit(&q->stage, job->dst, job->count);
    else axe_host_decrypt(&job->key, job->dst, 184);
    clear_key(&job->key);
    job->id = 0;
    --q->count;
    for (unsigned i = pos; i < q->count; ++i) q->order[i] = q->order[i+1];
    return 1;
}

static void make_room(dvbcsa_bs_queue_t *q)
{
    for (unsigned i = 0; i < q->count; ++i)
        if (collect(q, i, 1)) return;
    collect(q, 0, 0);
}

static void submit(dvbcsa_bs_queue_t *q, const struct dvbcsa_bs_batch_s *p, unsigned n)
{
    if (!has_payload(p, n)) return;
    if (q->count == WINDOW) make_room(q);
    int current = acquire_device();
    int rc = -1;
    if (current >= 0) {
        pack(&q->stage, &q->key, p, n);
        rc = ioctl(current, AXE_ENQUEUE_ONE, &q->stage);
        if (rc < 0 && errno == EBUSY && q->count) {
            make_room(q);
            pack(&q->stage, &q->key, p, n);
            rc = ioctl(current, AXE_ENQUEUE_ONE, &q->stage);
        }
        if (rc < 0 && (errno == ENOTTY || errno == EOVERFLOW)) {
            /* Older modules and exhausted ID space still support CALL. */
            rc = ioctl(current, AXE_CALL, &q->stage);
            if (!rc) commit(&q->stage, p, n);
            release_device(rc && errno != EBUSY);
        } else if (rc >= 5 && (rc & 3) == 1) {
            struct pending *job = q->jobs;
            while (job->id) ++job;
            job->id = (unsigned)rc >> 2;
            job->dev = current;
            job->count = n;
            job->key = q->key;
            memcpy(job->dst, p, n*sizeof(*p));
            job->dst[n] = (struct dvbcsa_bs_batch_s){0};
            q->order[q->count++] = job;
            rc = 0;
        } else {
            release_device(rc >= 0 || errno != EBUSY);
            rc = -1;
        }
    }
    if (rc) {
        struct dvbcsa_bs_batch_s local[33];
        memcpy(local, p, n*sizeof(*p));
        local[n] = (struct dvbcsa_bs_batch_s){0};
        axe_host_decrypt(&q->key, local, 184);
    }
}

int dvbcsa_bs_queue_submit_many(dvbcsa_bs_queue_t *q, const struct dvbcsa_bs_batch_s *p,
                                unsigned count)
{
    if (!q || !q->keyed || !p) return EINVAL;
    for (unsigned i = 0; i < count; ++i)
        if (!p[i].data || p[i].len > 184) return EINVAL;
    int saved = errno, cancel;
    if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel)) return EINVAL;
    while (count) {
        unsigned n = count > 32 ? 32 : count;
        submit(q, p, n);
        p += n;
        count -= n;
    }
    errno = saved;
    pthread_setcancelstate(cancel, NULL);
    return 0;
}

int dvbcsa_bs_queue_submit(dvbcsa_bs_queue_t *q, const struct dvbcsa_bs_batch_s *p)
{
    int n = p ? batch_size(p) : -1;
    return n < 0 ? EINVAL : dvbcsa_bs_queue_submit_many(q, p, n);
}

unsigned dvbcsa_bs_queue_poll(dvbcsa_bs_queue_t *q)
{
    int saved = errno, cancel;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel);
    for (unsigned i = 0; i < q->count;)
        if (!collect(q, i, 1)) ++i;
    errno = saved;
    pthread_setcancelstate(cancel, NULL);
    return q->count;
}

void dvbcsa_bs_queue_flush(dvbcsa_bs_queue_t *q)
{
    if (!q) return;
    int saved = errno, cancel;
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel);
    while (q->count) collect(q, 0, 0);
    clear_key(&q->stage.key);
    clear_key(&q->key);
    q->keyed = 0;
    errno = saved;
    pthread_setcancelstate(cancel, NULL);
}

void dvbcsa_bs_queue_free(dvbcsa_bs_queue_t *q)
{
    dvbcsa_bs_queue_flush(q);
    free(q);
}
