/* The same payload/guard comparison runs natively with injected errors
 * and on SH4 against the actual queue. Never uses DVB devices. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "rt-batch.h"
#include "dvbcsa_queue.h"

extern _Thread_local unsigned axe_rt_done;
void axe_host_decrypt(const dvbcsa_bs_key_t *, const struct dvbcsa_bs_batch_s *, unsigned);

#ifdef MOCK
static struct axe_batch replies[16];
static unsigned active[16], issued, busy, delay, fails, tries, calls, waits;
static int offline, old;

static int fake_open(const char *path, int flags, ...)
{
    assert(!strcmp(path, "/proc/" AXE_BATCH_NODE));
    if (offline) { errno = ENOENT; return -1; }
    return 42;
}

static int fake_ioctl(int dev, unsigned long op, struct axe_batch *b)
{
    assert(dev == 42);
    if (op == AXE_ENQUEUE_ONE) {
        if (old) { errno = old; return -1; }
        if (busy) { --busy; errno = EBUSY; return -1; }
        unsigned id = ++issued;
        assert(id < 16);
        active[id] = 1;
        replies[id] = *b;
        return (int)(id*4+1);
    }
    if (op == AXE_CALL) ++calls;
    else {
        unsigned id;
        memcpy(&id, b, sizeof(id));
        assert(id && id < 16 && active[id]);
        if (op == AXE_TRY) {
            ++tries;
            if (id <= delay) { errno = EAGAIN; return -1; }
        } else {
            assert(op == AXE_WAIT);
            ++waits;
        }
        active[id] = 0;
        if (fails == id) {
            memset(b, 0x55, sizeof(*b));
            errno = EFAULT;
            return -1;
        }
        *b = replies[id];
    }
    struct dvbcsa_bs_batch_s p[33] = {0};
    for (unsigned i = 0; i < 32; ++i)
        p[i] = (struct dvbcsa_bs_batch_s){b->data[i], b->len[i]};
    axe_host_decrypt(&b->key, p, 184);
    return op == AXE_CALL ? 0 : 1;
}

#define open fake_open
#define ioctl fake_ioctl
#define close(x) ((void)(x))
#include "lib-route.c"
#endif

enum { N = 161 };
static unsigned char a[N][186], ref[N][186];

static void check(unsigned mode)
{
    dvbcsa_bs_queue_t *q = dvbcsa_bs_queue_alloc();
    dvbcsa_bs_key_t *k = dvbcsa_bs_key_alloc();
    struct dvbcsa_bs_batch_s p[N], r[33];
    assert(k && q);
    for (unsigned i = 0; i < N; ++i) {
        memset(a[i], i+mode, sizeof(a[i]));
        p[i] = (struct dvbcsa_bs_batch_s){a[i]+1, i%3 ? 184 : (i*19)%185};
    }
    memcpy(ref, a, sizeof(a));
    assert(dvbcsa_bs_queue_submit_many(q, p, N) == EINVAL);
    for (unsigned off = 0; off < N; off += 32) {
        unsigned n = N-off < 32 ? N-off : 32;
        dvbcsa_cw_t cw = {off < 96 ? 11 : 23, mode, 3, 5, 7, 9, 11, 13};
        dvbcsa_bs_key_set(cw, k);
        for (unsigned j = 0; j < n; ++j)
            r[j] = (struct dvbcsa_bs_batch_s){ref[off+j]+1, p[off+j].len};
        r[n].data = NULL;
        axe_host_decrypt(k, r, 184);
        if (off == 0) {
            dvbcsa_bs_queue_set_key(q, k);
            struct dvbcsa_bs_batch_s empty[2] = {{a[0]+1, 0}, {0}};
            dvbcsa_bs_decrypt(k, empty, 184);
            assert(!dvbcsa_bs_queue_submit(q, empty));
#ifdef MOCK
            assert(!issued && !calls && !users);
#endif
            p[95].len = 185;
            assert(dvbcsa_bs_queue_submit_many(q, p, 96) == EINVAL);
            p[95].len = 184;
            assert(!dvbcsa_bs_queue_submit_many(q, p, 96));
        }
        if (off == 96) {
            dvbcsa_bs_queue_set_key(q, k);
            for (unsigned j = 0; j < n; ++j) r[j] = p[off+j];
            assert(!dvbcsa_bs_queue_submit(q, r));
#ifdef MOCK
            if (mode == 0) {
                assert(users == 4 && !waits);
                delay = 2;
                assert(dvbcsa_bs_queue_poll(q) == 2 && active[1] && active[2]);
            }
            if (mode == 1) delay = 16;
            if (mode == 2) busy = 1;
            if (mode == 3) busy = 2;
#endif
            assert(!dvbcsa_bs_queue_submit_many(q, p+128, N-128));
        }
    }
    dvbcsa_bs_key_free(k);
    memset(p, 0, sizeof(p));
    memset(r, 0, sizeof(r));
    if (mode != 1) {
        dvbcsa_bs_queue_flush(q);
        assert(!dvbcsa_bs_queue_poll(q));
        assert(dvbcsa_bs_queue_submit(q, p) == EINVAL);
    }
    dvbcsa_bs_queue_free(q);
    assert(!memcmp(a, ref, sizeof(a)));
}

int main(void)
{
#ifdef MOCK
    for (unsigned mode = 0; mode < 8; ++mode) {
        issued = tries = waits = calls = busy = delay = 0;
        fd = -1;
        retry_ms = 0;
        old = mode == 4 ? ENOTTY : mode == 5 ? EOVERFLOW : 0;
        offline = mode == 6;
        fails = mode == 7 ? 3 : 0;
        check(mode);
        assert(!users && !stale && !busy);
        for (unsigned i = 1; i <= issued; ++i) assert(!active[i]);
        if (mode == 1) assert(tries == 8 && waits == 6);
        if (mode == 2 || mode == 3) assert(issued == (mode == 2 ? 6 : 5));
        if (old) assert(calls == 6);
        if (offline) assert(!issued && !calls);
        if (fails) assert(fd == -1);
    }
    puts("PASS queue: reverse, busy, copy fault, legacy, offline, keys, tails and guards");
#else
    unsigned baseline = axe_rt_done;
    FILE *f = fopen("/sys/module/axe_rt/parameters/ticket_last", "r");
    unsigned before, after;
    if (!f || fscanf(f, "%u", &before) != 1) return 4;
    fclose(f);
    /* A cold resident worker starts on the first open request. */
    for (unsigned i = 0;; ++i) {
        int dev = open("/proc/" AXE_BATCH_NODE, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (dev >= 0) {
            close(dev);
            break;
        }
        if (errno != EAGAIN || i >= 150) {
            perror("RT queue");
            return 5;
        }
        usleep(10000);
    }
    for (unsigned i = 0; i < 128; ++i) check(i);
    f = fopen("/sys/module/axe_rt/parameters/ticket_last", "r");
    if (!f || fscanf(f, "%u", &after) != 1) return 4;
    fclose(f);
    printf("ticket_last %u -> %u\n", before, after);
    printf("Verified 768 batches: RT=%u HOST=%u\n", axe_rt_done-baseline,
           768-(axe_rt_done-baseline));
    if (axe_rt_done == baseline || after <= before) return 6;
#endif
    return 0;
}
