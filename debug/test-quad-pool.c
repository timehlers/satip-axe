/* Run the actual prefix handoff with a wrapped ring and simulated DVB reads. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/types.h>
typedef unsigned u32;
typedef unsigned char u8;
typedef long ktime_t;
typedef int atomic_t;
#define ATOMIC_INIT(x) (x)
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
#define module_param(...)
#define __user
#define PAGE_SHIFT 12
#define HZ 100
#define max(x,y) ((x)>(y)?(x):(y))
#define min_t(t,x,y) ((t)(x)<(t)(y)?(t)(x):(t)(y))
#define ktime_get() 0L
#define ktime_us_delta(a,b) ((a)-(b))
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define DEFINE_MUTEX(name) int name
#define mutex_trylock(l) (!pool_alloc_lock)
#define mutex_unlock(l) ((void)0)
#define time_before(a,b) ((a)<(b))
#define atomic_add_unless(p,n,v) (*(p)==(v)?0:(*(p)+=(n)))
#define atomic_dec(p) (--*(p))
static int fail_alloc, drain_mem;
static void *mock_alloc(size_t n);
#define __vmalloc(n,g) mock_alloc(n)
#define vfree(p) free(p)
static unsigned long jiffies = 1;
static long available = 20000;
static void *mock_alloc(size_t n) {
    if(drain_mem) available=100;
    return fail_alloc ? NULL : malloc(n);
}
#define si_mem_available() available
struct file { int f_flags; unsigned ad; };
struct dvb_ringbuffer { u8 *data; unsigned size,pread,pwrite; int error; };
struct core { ssize_t (*read)(struct file *,char *,size_t,loff_t *); };
static struct axe_dmx {
    struct { struct dvb_ringbuffer dvr_buffer; bool exit,may_do_mmap; } dev;
    struct core *core;
} streams[4];
static unsigned dvb_ringbuffer_avail(struct dvb_ringbuffer *r) {
    return (r->size + r->pwrite - r->pread) % r->size;
}
static void dvb_ringbuffer_init(struct dvb_ringbuffer *r,u8 *data,unsigned size) {
    *r = (struct dvb_ringbuffer){.data=data,.size=size};
}
static ssize_t dvb_ringbuffer_read_user(struct dvb_ringbuffer *r,char *dst,size_t n) {
    assert(n<=dvb_ringbuffer_avail(r));
    for (size_t i=0;i<n;i++) {
        dst[i]=r->data[r->pread];
        r->pread=(r->pread+1)%r->size;
    }
    return n;
}
#define smp_store_release(p,v) (*(p)=(v))
static unsigned dvb_ringbuffer_free(struct dvb_ringbuffer *r) {
    return r->size-1-dvb_ringbuffer_avail(r);
}
static ssize_t dvb_ringbuffer_write(struct dvb_ringbuffer *r,u8 *src,size_t n) {
    assert(n<=dvb_ringbuffer_free(r));
    for(size_t i=0;i<n;i++) {
        r->data[r->pwrite]=src[i];
        r->pwrite=(r->pwrite+1)%r->size;
    }
    return n;
}
static void dvb_ringbuffer_flush(struct dvb_ringbuffer *r) {
    r->pread=r->pwrite;
    r->error=0;
}
#include "quad-pool.h"
static ssize_t normal(struct file *f,char *dst,size_t n,loff_t *pos) {
    struct dvb_ringbuffer *r=&streams[f->ad].dev.dvr_buffer;
    if (!dvb_ringbuffer_avail(r)) return -EAGAIN;
    return dvb_ringbuffer_read_user(r,dst,min_t(size_t,n,dvb_ringbuffer_avail(r)));
}
int main(void) {
    struct file f={.f_flags=O_NONBLOCK};
    struct core ops={normal};
    char dst[50008];
    unsigned len=RESERVE_BYTES*3/4;
    for (unsigned i=0;i<3;i++) {
        struct dvb_ringbuffer *r=&streams[i].dev.dvr_buffer;
        dvb_ringbuffer_init(r,malloc(RESERVE_BYTES),RESERVE_BYTES);
        r->pread=RESERVE_BYTES/2;
        r->pwrite=RESERVE_BYTES/4;
        for(unsigned j=0;j<len;j++) r->data[(r->pread+j)%r->size]=(u8)j;
        if(i<2) pool_grow(&streams[i],&prefixes[i]);
    }
    jiffies+=HZ;
    for(unsigned i=0;i<2;i++) {
        streams[i].dev.dvr_buffer.pwrite=len;
        pool_grow(&streams[i],&prefixes[i]);
        assert(prefixes[i].second==1 && prefixes[i].middle.data);
    }
    pool_grow(&streams[2],&prefixes[2]);
    assert(loans==POOL_LIMIT && prefixes[2].limit_hits==1);
    for(unsigned i=0;i<2;i++)
        pool_release(&prefixes[i],&prefixes[i].middle);
    unsigned prior_frees=prefixes[0].frees;
    assert(loans==2 && prefixes[2].denied==1);
    struct dvb_ringbuffer *live=&streams[0].dev.dvr_buffer;
    streams[0].core=&ops;
    live->data[0]=42;
    live->pwrite=188;
    assert(pool_fill(0,live)==len+188);
    for(unsigned off=0;off<len;) {
        ssize_t got=pool_read(streams,&f,dst,sizeof dst,NULL);
        assert(got>0);
        for(int j=0;j<got;j++) assert((u8)dst[j]==(u8)(off+j));
        off+=got;
    }
    assert(loans==1 && prefixes[0].frees==prior_frees+1);
    assert(pool_read(streams,&f,dst,188,NULL)==188 && dst[0]==42);
    pool_drop(&streams[1]);
    jiffies+=HZ;
    live->pread=RESERVE_BYTES/4-188;
    live->pwrite=RESERVE_BYTES-188;
    for(unsigned j=0;j<len;j++) live->data[live->pread+j]=(u8)j;
    pool_grow(streams,prefixes);
    assert(loans==1);
    unsigned queued=RESERVE_BYTES-188;
    live->pread=0;
    live->pwrite=RESERVE_BYTES*7/8;
    pool_recycle(streams,prefixes);
    assert(!prefixes[0].moved_pkts && !live->pread);
    live->pread=RESERVE_BYTES-376;
    live->pwrite=live->pread-188;
    for(unsigned j=0;j<queued;j++) live->data[(live->pread+j)%live->size]=(u8)(len+j);
    for(unsigned off=0;off<len+queued;) {
        ssize_t got=pool_read(streams,&f,dst,sizeof dst,NULL);
        assert(got>0);
        for(int j=0;j<got;j++) assert((u8)dst[j]==(u8)(off+j));
        if(!off) {
            assert(prefixes[0].moved_pkts==532);
            assert(dvb_ringbuffer_free(live)>=sizeof dst);
            for(unsigned j=0;j<sizeof dst;j++) dst[j]=(u8)(len+queued+j);
            dvb_ringbuffer_write(live,(u8 *)dst,sizeof dst);
            queued+=sizeof dst;
        }
        off+=got;
    }
    assert(!loans && prefixes[0].rotations==1 && prefixes[0].frees==prior_frees+2);
    struct prefix *p=prefixes;
    for(unsigned fail=0;fail<2;fail++) {
        unsigned full=RESERVE_BYTES-188;
        unsigned off=0;
        for(unsigned i=0;i<3;i++) {
            live->pread=RESERVE_BYTES-376;
            live->pwrite=live->pread-188;
            for(unsigned j=0;j<full;j++)
                live->data[(live->pread+j)%live->size]=(u8)(i*full+j);
            jiffies+=HZ;
            if(i<2) pool_grow(streams,p);
        }
        assert(loans==2 && p->middle.data && pool_fill(0,live)==3*full);
        assert(loans==2 && !prefixes[2].old.data);
        if(fail) live->error=-EOVERFLOW;
        while(off<(3-fail)*full) {
            ssize_t n=pool_read(streams,&f,dst,sizeof dst,NULL);
            assert(n>0);
            for(int j=0;j<n;j++) assert((u8)dst[j]==(u8)(off+j));
            if(!off && fail) {
                assert(!live->error && p->gap_bytes==full && !dvb_ringbuffer_avail(live));
                u8 fresh[188]={42};
                dvb_ringbuffer_write(live,fresh,sizeof fresh);
            }
            off+=n;
        }
        assert(!loans && off==(3-fail)*full && p->grows==p->frees);
        if(fail) {
            assert(p->error_fill==3*full && p->recovered==1);
            assert(pool_read(streams,&f,dst,0,NULL)==0 && p->gap_bytes==full);
            assert(pool_read(streams,&f,dst,188,NULL)==-EOVERFLOW);
            assert(pool_read(streams,&f,dst,188,NULL)==188 && dst[0]==42);
        }
    }
    assert(p->second==2+prior_frees);
    unsigned denied=prefixes[2].denied;
    available=POOL_PAGES(RESERVE_BYTES + POOL_FLOOR)-1;
    jiffies+=HZ;
    pool_grow(&streams[2],&prefixes[2]);
    assert(!loans && prefixes[2].denied==denied+1);
    assert(prefixes[2].low_mem==1);
    pool_alloc_lock=1;
    jiffies+=HZ;
    pool_grow(&streams[2],&prefixes[2]);
    assert(!loans && prefixes[2].lock_busy==1);
    pool_alloc_lock=0;
    available=20000;
    fail_alloc=1;
    pool_grow(&streams[2],&prefixes[2]);
    assert(!loans && prefixes[2].alloc_fail==1);
    fail_alloc=0;
    drain_mem=1;
    jiffies+=HZ;
    pool_grow(&streams[2],&prefixes[2]);
    assert(!loans && prefixes[2].low_mem==2);
    drain_mem=0;
    available=POOL_PAGES(RESERVE_BYTES + POOL_FLOOR);
    streams[2].dev.dvr_buffer.pwrite++;
    jiffies+=HZ;
    pool_grow(&streams[2],&prefixes[2]);
    assert(!loans && prefixes[2].stale==1);
    streams[2].dev.dvr_buffer.pwrite--;
    jiffies+=HZ;
    pool_grow(&streams[2],&prefixes[2]);
    assert(loans==1);
    streams[2].core=&ops;
    f.ad=2;
    ++tune_epoch[2];
    assert(pool_read(&streams[2],&f,dst,sizeof dst,NULL)==-EAGAIN);
    assert(!loans);
    for(unsigned i=0;i<3;i++) free(streams[i].dev.dvr_buffer.data);
}
