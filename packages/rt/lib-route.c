#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include "rt-batch.h"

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
    /* Each ioctl owns its reply. Keep the shared file pinned across
     * concurrent calls, including a session shutdown or timeout. */
    current = fd;
    users++;
done:
    pthread_mutex_unlock(&gate);
    return current;
}

static int transport(int current, struct axe_batch *b)
{
    int ok = ioctl(current, AXE_CALL, b) == 0;
    int err = errno;
    pthread_mutex_lock(&gate);
    if (!ok && err != EBUSY) stale = 1;
    if (!--users && stale) {
        close(fd);
        fd = -1;
        stale = 0;
    }
    pthread_mutex_unlock(&gate);
    return ok;
}

void dvbcsa_bs_decrypt(const struct dvbcsa_bs_key_s *key,
                       const struct dvbcsa_bs_batch_s *p, unsigned maxlen)
{
    int saved = errno;
    if (maxlen == 184 && p[0].data) {
        int cancel;
        if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel)) goto host;
        unsigned n = 0, active = 0;
        for (; n < 32 && p[n].data; n++) {
            if (!p[n].len) continue;
            if (p[n].len > 184) {
                pthread_setcancelstate(cancel, NULL);
                goto host;
            }
            active++;
        }
        if (!active) {
            pthread_setcancelstate(cancel, NULL);
            goto host;
        }
        int current = acquire_device();
        if (current < 0) {
            pthread_setcancelstate(cancel, NULL);
            goto host;
        }
        struct axe_batch b = {0};
        for (unsigned i = 0; i < n; i++) {
            b.len[i] = p[i].len;
            memcpy(b.data[i], p[i].data, p[i].len);
        }
        b.key = *key;
        int ok = transport(current, &b);
        /* Commit only a complete reply, using the original caller lengths. */
        if (ok)
            for (unsigned i = 0; i < n; i++)
                memcpy(p[i].data, b.data[i], p[i].len);
        for (volatile unsigned char *q = (unsigned char *)&b;
             q < (unsigned char *)&b + sizeof(b.key); q++) *q = 0;
        pthread_setcancelstate(cancel, NULL);
        errno = saved;
        if (ok) {
            axe_rt_done++;
            return;
        }
    }
host:
    errno = saved;
    axe_host_decrypt(key, p, maxlen);
}
