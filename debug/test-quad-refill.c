/* Host differential test. Compile with -Ikernel/drivers. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
enum { PID_SLOTS = 64, TS_BYTES = 188, DMX_TYPE_SEC, DMX_TYPE_TS, TS_PACKET };
#include "quad-cc.h"

/* Use the unmodified packet-at-a-time monitor as the oracle. */
#define cc_index ref_index
#define cc_slots ref_slots
#define cc_slot ref_slot
#define cc_totals ref_totals
#define cc_stats ref_stats
#define cc_reset ref_reset
#define dma_cc ref_dma
#define cc_map ref_map
#define cc_observe ref_observe
#include "cc-reference.h"
#undef cc_slots
#undef cc_totals
#undef cc_reset
#undef dma_cc
#undef cc_map
#undef cc_observe

static void check_cc(void)
{
    static u8 data[512][188], last[64][188];
    dma_cc = ref_dma = true;
    for (int i = 0; i < 64; ++i) {
        cc_map(0, i, 8191, i);
        ref_map(0, i, 8191, i);
    }
    for (int j = 0; j < 2000; j++) {
        if (!(j % 97)) cc_reset[0] = ref_reset[0] = true;
        int span = j % 2 ? 32 : 33 + j % 480;
        for (int k = 0; k < span; ++k) {
            int i = j % 3 ? (j + k % 3) % 64 : k % 64;
            u8 *p = data[k];
            memcpy(p, last[i], 188);
            int n = 32*j + k;
            if (n % 11 || !p[0]) {
                p[0] = n % 43 ? 0x47 : 0;
                p[2] = i;
                p[3] = 0x10 | ((p[3] + (n % 29 ? 1 : 3)) & 15);
                if (!(n % 17)) { p[3] |= 0x20; p[4] = 183; }
                if (!(n % 19)) { p[3] = 0x20; p[4] = 183; p[5] = 128; }
                memcpy(last[i], p, 188);
            }
            cc_observe(0, i, p);
            ref_observe(0, i, p);
        }
        cc_finish(0);
        assert(!cc_used && !memcmp(cc_totals, ref_totals, sizeof(cc_totals)));
        for (int i = 0; i < 64; ++i) {
            assert(!cc_last[i]);
            assert(cc_slots[0][i].age == ref_slots[0][i].age);
            assert(cc_slots[0][i].state.seen == ref_slots[0][i].state.seen);
            if (cc_slots[0][i].state.seen)
                assert(!memcmp(&cc_slots[0][i].state, &ref_slots[0][i].state,
                               sizeof(struct axe_ts_cc)));
        }
    }
}

#define AXE_DVR_BLOCK
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define READ_ONCE(x) (x)
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define spin_lock(l)
#define spin_unlock(l)
#define wake_up(q) ((void)0)
#define list_for_each_entry(f,h,m) for ((f)=*(h); (f); (f)=(f)->next)
#define dvb_dmx_axe_batch_allowed() true
struct dvb_demux_feed {
    int type, pid, ts_type;
    struct { struct { int is_filtering; } ts; } feed;
    struct dvb_demux_feed *next;
};
struct dvb_demux { struct dvb_demux_feed *feed_list; };
struct dvb_ringbuffer { int size, error; u8 *data; };
struct axe_dmx {
    struct dvb_demux demux;
    int reader;
    struct { int may_do_mmap; struct dvb_ringbuffer dvr_buffer; } dev;
} streams[4];
static int bytes_written, sections_seen, fallback_seen;
#define dvb_ringbuffer_free(b) ((b)->size - 1)
#define dvb_ringbuffer_avail(b) 0
#define dvb_ringbuffer_write(b,p,n) (bytes_written += (n), (n))
#define dvb_dmx_axe_packet_locked(d,p) (++sections_seen)
#define dvb_dmx_swfilter_packets(d,p,n) (++fallback_seen)
#include "quad-runs.h"

int main(void)
{
    check_cc();
    u8 packet[188] = {0x47, 0, 7};
    struct dvb_demux_feed sec = {.type=DMX_TYPE_SEC, .pid=7};
    struct dvb_demux_feed ts = {.type=DMX_TYPE_TS, .pid=7, .ts_type=TS_PACKET};
    for (int j = 0; j < 1000; ++j) {
        int a = j % 4;
        streams[a].reader = 1;
        streams[a].dev.dvr_buffer = (struct dvb_ringbuffer){4096, 0, packet};
        streams[a].demux.feed_list = &ts;
        ts.feed.ts.is_filtering = !!(j & 8);
        ts.pid = j & 16 ? 7 : 8;
        ts.next = j & 32 ? &sec : NULL;
        ts.ts_type = j & 64 ? 0 : TS_PACKET;
        sparse_pid = !(j & 128);
        for (int k = 0; k < 2; ++k) {
            bytes_written = sections_seen = fallback_seen = 0;
            quad_runs(a, packet, 1);
            assert(fallback_seen == !ts.ts_type);
            assert(sections_seen == (ts.ts_type && ts.next));
            assert(bytes_written == (ts.ts_type && !ts.next && ts.pid == 7 &&
                               ts.feed.ts.is_filtering ? 188 : 0));
        }
    }
    puts("PASS CC spans through 512 packets and 2000 DVR routing checks");
}
