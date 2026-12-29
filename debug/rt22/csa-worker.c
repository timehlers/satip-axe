#include "dvbcsa/dvbcsa.h"
#include "dvbcsa_bs.h"
#ifdef AXE_BATCH
#include "rt-batch.h"
#include <string.h>
#ifdef AXE_TICKS
#define TSTR (*(volatile unsigned char *)0xffd80004u)
#define TCOR2 (*(volatile unsigned *)0xffd80020u)
#define TCNT2 (*(volatile unsigned *)0xffd80024u)
#define TCR2 (*(volatile unsigned short *)0xffd80028u)
#define TRACE ((volatile unsigned *)0xb4090000u)
static void timer_control(unsigned stop)
{
    if (stop) {
        if (TRACE[4] == 1 && TSTR == 4) {
            TSTR = 0;
            TCR2 = TRACE[5];
            TCOR2 = TRACE[6];
            TCNT2 = TRACE[7];
            TRACE[4] = TSTR == 0 ? 3 : 4;
        }
        return;
    }
    if (TRACE[4]) return;
    if (TSTR || TCR2) {
        TRACE[4] = 2;
        return;
    }
    TRACE[5] = TCR2;
    TRACE[6] = TCOR2;
    TRACE[7] = TCNT2;
    TCOR2 = ~0u;
    TCNT2 = ~0u;
    TSTR = 4;
    TRACE[4] = 1;
}
#endif

static unsigned process(const unsigned *src, unsigned *dst, unsigned count, unsigned op)
{
    struct axe_batch local;
    struct dvbcsa_bs_batch_s batch[33] = {0};
#ifdef AXE_TICKS
    timer_control(op);
    if (op == 1) return count;
#endif
    if (op || count != sizeof(local)/4) return 0;
#ifdef AXE_WORD_IO
    /* Ring slots and the local ABI are word aligned. Keep the private
     * copy: the shared input must not be used after validation. */
    typedef unsigned word __attribute__((may_alias));
    _Static_assert(sizeof(word) == 4 && _Alignof(struct axe_batch) >= 4 &&
                   __builtin_offsetof(struct axe_batch, data) == 512, "ring layout");
    word *words = (word *)&local;
    for (unsigned i = 0; i < sizeof(local)/4; ++i)
        words[i] = src[i];
#else
    memcpy(&local, src, sizeof(local));
#endif
    unsigned n = 0;
    for (unsigned i = 0; i < 32; ++i) {
        if (local.len[i] > 184) return 0;
        if (!local.len[i]) continue;
        batch[n].data = local.data[i];
        batch[n++].len = local.len[i];
    }
    if (!n) return 0;
#ifdef AXE_TICKS
    TRACE[1] = TCNT2;
#endif
    dvbcsa_bs_decrypt(&local.key, batch, 184);
#ifdef AXE_TICKS
    TRACE[2] = TCNT2;
#endif
    /* Return no schedule; the first 512 bytes are reserved. */
#ifdef AXE_WORD_IO
    volatile unsigned *reply = dst;
    for (unsigned i = 0; i < 128; ++i)
        reply[i] = 0;
    for (unsigned i = 128; i < sizeof(local)/4; ++i)
        reply[i] = words[i];
#else
    memset(dst, 0, 512);
    memcpy(dst + 128, local.data, sizeof(local.data));
#endif
    return count;
}
#ifdef AXE_RING
#include "ring.h"
/* Control and replies use the uncached alias. Never accept addresses from RAM. */
static unsigned consume(unsigned count)
{
    unsigned seq = 1;
    timer_control(0);
    for (;;) {
        unsigned off = RING_OFFSET(seq);
        volatile unsigned *request = (volatile unsigned *)(0xb4040000u + off);
        volatile unsigned *result = (volatile unsigned *)(0xb4080000u + off);
        unsigned probe = TCNT2;
#ifdef AXE_FEED
        /* Observe both milestones BEFORE testing the token. A concurrent
         * submission can be missed, but cannot make a late job look early. */
        unsigned queued = request[1];
        unsigned picked = request[2];
#endif
        unsigned token = *request;
        unsigned ready = token == seq ? RT_PROBE_READY : 0;
#ifdef AXE_FEED
        if (!ready && token != RING_STOP) {
            if (picked == seq) ready = RT_PICKED;
            else if (queued == seq) ready = RT_QUEUED;
        }
#endif
        while (token != seq) {
            if (token == RING_STOP) {
                timer_control(1);
                return count;
            }
            token = *request;
        }
        unsigned begin = TCNT2;
        const unsigned *in = (const unsigned *)(0x94040020u + off);
        for (unsigned i=0; i<AXE_BATCH_BYTES/4; i+=8)
            __asm__ volatile("ocbi @%0" :: "r"(in+i) : "memory");
        unsigned n = process(in, (unsigned *)(0xb4080020u + off), count, 0);
        volatile unsigned *lo = (volatile unsigned *)0x94017fe0u;
        volatile unsigned *hi = (volatile unsigned *)0x9401ffe0u;
        for (unsigned i=0;i<8;i++)
            if (lo[i] != 0xa5a5a5a5u || hi[i] != 0xa5a5a5a5u) n=0;
        result[1] = begin;
        result[2] = TRACE[1];
        result[3] = TRACE[2];
        result[4] = TCNT2;
        unsigned ticks = probe - begin;
        if (ticks > RT_PROBE_MAX) ticks = RT_PROBE_MAX;
        result[5] = TRACE[4] | ready | (ticks << RT_PROBE_SHIFT);
        result[6] = ~seq;
        /* Drain uncached writes before publishing the sequence. */
        __asm__ volatile("" ::: "memory");
        if (result[6] != ~seq) return 0;
        *result = n == count ? seq : RING_ERROR;
        if (!n) return 0;
        seq++;
    }
}
#endif

unsigned worker(const unsigned *src, unsigned *dst, unsigned count, unsigned op)
{
#ifdef AXE_RING
    if (op == 2 && count == AXE_BATCH_BYTES/4) return consume(count);
#endif
    return process(src, dst, count, op);
}
#else
#include "testkey.h"

_Static_assert(BS_BATCH_SIZE == 32 && sizeof(struct dvbcsa_bs_key_s) == 480, "uint32 backend");

unsigned worker(const unsigned *src, unsigned *dst, unsigned count, unsigned op)
{
	struct dvbcsa_bs_batch_s batch[33];
	unsigned scratch[32 * 46];
	if (op || (count != 1472 && count != 2944 && count != 5888))
		return 0;
	for (unsigned i = 0; i < 32; i++) {
		batch[i].data = (unsigned char *)&scratch[i * 46];
		batch[i].len = 184;
	}
	batch[32].data = NULL;
	for (unsigned off = 0; off < count; off += 1472) {
		for (unsigned i = 0; i < 1472; i++)
			scratch[i] = src[off + i];
		dvbcsa_bs_decrypt(&testkey, batch, 184);
		for (unsigned i = 0; i < 1472; i++)
			dst[off + i] = scratch[i];
	}
	return count;
}

#endif
#ifndef HOST_TEST
void *memcpy(void *dst, const void *src, size_t n)
{
	unsigned char *d = dst;
	const unsigned char *s = src;
	while (n--) *d++ = *s++;
	return dst;
}
void *memset(void *dst, int x, size_t n)
{
	unsigned char *d = dst;
	while (n--) *d++ = x;
	return dst;
}
#endif
