#!/bin/sh
# Run against src/ after the normal minisatip queue patches.
set -eu
lab=$(cd "$(dirname "$0")/rt22" && pwd)
cd "$1"
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cp pmt.cpp "$t/"
patch -s -R -F0 -d "$t" -p1 < "$lab/patches/mini-lastpid.patch"
sh "$lab/test-mini-lastpid.sh" "$t" "$PWD"
{
    cat <<'CPP'
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>
constexpr int MAX_PIDS = 128, PID_STATE_ACTIVE = 1, DVB_FRAME = 188;
struct SPid { int pid, flags; };
struct adapter { SPid pids[MAX_PIDS]; };
CPP
    sed -n '/^class ActivePidIndex {/,/^};/p' pmt.cpp
    sed -n '/^static inline int get_adaptation_len(/,/^}/p' pmt.h
    cat <<'CPP'
void check_index() {
    adapter ad = {};
    SPid *expected[8193] = {};
    for (int i = 0; i < MAX_PIDS; ++i) {
        int pid = 256 * (i % 32) + 255 - i / 32;
        if (i == 9) pid = 8192;
        if (i == 10) pid = 255;
        if (i == 11) pid = -1;
        ad.pids[i] = {pid, i != 12};
        if (i != 12 && pid >= 0) expected[pid] = &ad.pids[i];
    }
    ActivePidIndex index(&ad);
    ad.pids[10].pid = 42;
    for (int i = 0; i <= 8192; ++i) assert(index[i] == expected[i]);
    assert(!index[8193]);
}
struct dvbcsa_bs_batch_s { unsigned char *data; unsigned len; };
using SPMT_batch = dvbcsa_bs_batch_s;
struct dvbcsa_bs_key_s {};
struct SCW { dvbcsa_bs_key_s *key; };
struct dvbcsa_bs_queue_t {};
dvbcsa_bs_queue_t queue;
int offset, count, pending, flushes;
bool available;
unsigned char data[2000][188];
unsigned dvbcsa_bs_batch_size() { return 32; }
dvbcsa_bs_queue_t *dvbcsa_bs_queue_alloc() { return &queue; }
void dvbcsa_bs_queue_free(dvbcsa_bs_queue_t *) {}
void dvbcsa_bs_queue_set_key(dvbcsa_bs_queue_t *, const dvbcsa_bs_key_s *) {}
void verify(SPMT_batch *b) {
    int i = 0;
    while (b[i].data) {
        assert(i < 32 && count < 2000);
        int start = offset ? (count % 2 ? 4 : (count % 256 < 183 ? count % 256 + 5 : 188)) : 0;
        assert(b[i].data == data[count] + start);
        assert(b[i].len == unsigned(offset ? 188 - start : 184));
        ++count;
        ++i;
    }
}
void dvbcsa_bs_decrypt(const dvbcsa_bs_key_s *, SPMT_batch *b, int n) {
    assert(n == 184);
    verify(b);
}
int dvbcsa_bs_queue_submit(dvbcsa_bs_queue_t *, SPMT_batch *b) {
    if (!available) return 22;
    verify(b);
    ++pending;
    return 0;
}
void dvbcsa_bs_queue_flush(dvbcsa_bs_queue_t *) { ++flushes; pending = 0; }
CPP
    sed -n '/^void copy_batch(/,/^}/p; /^template<bool ts>/,/^}/p' csa.cpp
    cat <<'CPP'
void check_batches() {
    SCW cw = {};
    SPMT_batch p[2000];
    for (unsigned i = 0; i < 2000; ++i) {
        data[i][3] = i%2 ? 0x10 : 0x30;
        data[i][4] = i;
        p[i] = {data[i], 184};
    }
    for (int n : {0, 1, 31, 32, 33, 95, 96, 97, 256, 266, 267, 2000})
        for (int ok : {0, 1})
            for (offset = 0; offset < 2; ++offset) {
                available = ok;
                count = flushes = 0;
                if (offset) run_batches<true>(&cw, p, n);
                else run_batches<false>(&cw, p, n);
                assert(count == n && !pending && flushes == (n > 32));
            }
}
#include "mini-spans.h"
#include <cassert>
#include <cstdio>

int main() {
    check_index();
    check_batches();
    puts("PASS PID collisions, snapshots, direct TS and payload descriptors, fallback and tails");
    MiniSpans spans;
    int bytes;
    unsigned char data[257*188] = {};
    iovec out[256];
    uint32_t mask[257] = {};
    mask[0] = 1U << 31;
    mask[255] = 1U << 31;
    for (int n = 1; n <= 256; ++n) {
        spans.begin(data, n*188);
        for (int j = 0; j < n; ++j) {
            data[j*188] = 0x47;
            spans.record(j*188, j%4 == 0 ? 32 : j%4 == 1 ? 8191 : 31);
        }
        int size = spans.select(data, n*188, mask, out, bytes);
        assert(bytes == (n-(n+3)/4)*188);
        assert(size == (n+2)/4);
        for (int j = 0; j < size; ++j) {
            assert(out[j].iov_base == data + (4*j+1)*188);
            int left = n-4*j-1;
            assert(out[j].iov_len == 188U*(left < 3 ? left : 3));
        }
        mask[256] = 1;
        assert(spans.select(data, n*188, mask, out, bytes) == 1);
        assert(bytes == n*188);
        assert(out[0].iov_base == data && out[0].iov_len == n*188U);
        mask[256] = 0;
        assert(spans.select(data+188, n*188, mask, out, bytes) == -1);
        assert(!bytes);
    }
    spans.begin(data, 256*188);
    for (int j = 0; j < 256; ++j) spans.record(j*188, 31+j%2);
    assert(spans.select(data, 256*188, mask, out, bytes) == 128);
    assert(bytes == 128*188);
    assert(spans.select(data, 188, mask, out, bytes) == -1);
    data[0] = 0;
    spans.begin(data, 188);
    spans.record(0, 31);
    assert(spans.select(data, 188, mask, out, bytes) == -1);
    spans.begin(data, 257*188);
    assert(!spans.base);
    puts("PASS HTTP spans");
}
CPP
} | c++ -std=c++20 -Wall -Werror -O2 -I. -x c++ -o "$t/check" -
"$t/check"

{
    cat <<'CPP'
#include <sys/uio.h>
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <string>
using SFIFO = std::string;
struct sockets {
    SFIFO fifo;
    int flush_enqued_data=0, overflow=0, buffered_bytes=0;
} sock;

struct { int max_sbuf=1, log=0; } opts;
#define LOG(...)
#define LOGM(...)
#define LOG_AND_RETURN(n,...) return n
constexpr int DEFAULT_LOG=1;
int reply, dropped_bytes, buffered_bytes, writes;
int create_fifo(SFIFO*, size_t) { return 0; }
size_t fifo_used(SFIFO *q) { return q->size(); }
size_t fifo_available(SFIFO *q) { return 32-q->size(); }
void fifo_push(SFIFO *q, char *p, size_t n) { q->append(p,n); }
int writev_known(sockets *, iovec *, int, int len) {
    assert(len==9); ++writes; return reply;
}
void flush_enqued_data_if_neededf_needed(sockets *) {}
int socket_enque_highprio(sockets *, iovec *, int) { return 42; }
sockets *get_sockets(int id) { return id==1 ? &sock : nullptr; }
CPP
    sed -n '/^int copy_iovec_to_fifo(/,/^}/p; /^static int send_known(/,/^}/p; /^int mini_http_send(/,/^}/p; /^int sockets_writev_prio(/,/^}/p' socketworks.cpp
    cat <<'CPP'
int main() {
    char data[]="abcdefghi";
    iovec spans[]={{data,3},{data+3,4},{data+7,2}};
    for (int i=0;i<=9;++i) {
        sock={}; writes=0;
        reply=i?i:-EWOULDBLOCK;
        assert(mini_http_send(&sock,spans,3,9)==i);
        assert(writes==1 && sock.fifo==data+i);
    }
    sock.fifo="prior";
    assert(mini_http_send(&sock,spans,3,9)==0);
    assert(writes==1 && sock.fifo=="priorabcdefghi");
    assert(sockets_writev_prio(1,spans,3,1)==42);
    sock.fifo.assign(31,'x');
    assert(mini_http_send(&sock,spans,3,9)==0 && sock.overflow==9);
    sock={}; reply=-1;
    assert(mini_http_send(&sock,spans,3,9)==-1 && sock.fifo.empty());
    assert(mini_http_send(&sock,spans,0,0)==0 && writes==2);
    puts("PASS HTTP partial writes, FIFO, priority, overflow, error, empty");
}
CPP
} | c++ -std=c++17 -Wall -Werror -O2 -x c++ -o "$t/check-http-fifo" -
"$t/check-http-fifo"
