#include "ts-pool.h"
#include <cassert>
#include <cstdio>
#include <thread>

static void fill(TsWindow &w, int limit)
{
    while (w.available()<limit) {
        int n;
        auto p=w.reserve(n);
        assert(n>0 && n<=limit-w.available());
        memset(p,0x47,n);
        w.commit(n);
    }
}

int main()
{
    TsPool pool;
    const int M=TsPool::MiB;
    {
        TsWindow a(pool), b(pool), c(pool), d(pool);
        assert(a.valid() && b.valid() && c.valid() && d.valid());
        int n;
        auto first=a.reserve(n);
        fill(a,32*M);
        fill(b,24*M);
        fill(c,8*M);
        fill(d,8*M);
        c.reserve(n);
        assert(!n && pool.extra==10);
        unsigned char resident;
        assert(!mincore(first,1,&resident) && (resident&1));
        assert(a.get(n)==first && n==32*M);
        a.del(27*M);
        assert(a.maintain() && a.size()==8*M && pool.extra==4);
        assert(!mincore(first,1,&resident) && !(resident&1));
        assert(first[27*M]==0x47);
        fill(c,32*M);
        assert(pool.extra==10);
        puts("PASS 72 MiB ceiling, shrink 32->8, mincore, reuse");
    }
    assert(pool.extra==0);
    {
        TsWindow a(pool), b(pool), c(pool), d(pool);
        int n;
        fill(a,48*M);
        fill(b,8*M);
        fill(c,8*M);
        fill(d,8*M);
        a.reserve(n);
        assert(!n && pool.extra==10);
        b.reserve(n);
        assert(!n);
        assert(a.get(n) && n==48*M);
        a.del(n);
        assert(a.maintain() && a.size()==8*M && !pool.extra);
        fill(b,48*M);
        assert(pool.extra==10);
        puts("PASS 48+8+8+8 MiB, release and transfer");
    }
    assert(!pool.extra);
    {
        TsWindow r(pool);
        int n;
        auto first=r.reserve(n);
        // Advance without touching the bulk of the mapping.
        for (unsigned i=0;i<512;i++) {
            auto p=r.reserve(n);
            assert(n==8*M);
            p[n-1]=0x47;
            r.commit(n);
            assert(r.get(n)[n-1]==0x47);
            r.del(n);
            assert(r.maintain());
        }
        assert(r.reserve(n)==first && !r.available());
        puts("PASS 4 GiB counter rollover");
    }
    TsWindow w(pool);
    const int total=188*800000;
    std::thread producer([&]{
        for (int i=0;i<total;) {
            assert(w.maintain());
            int n;
            auto p=w.reserve(n);
            if (!n) { std::this_thread::yield(); continue; }
            if (n>27013) n=27013;
            if (n>total-i) n=total-i;
            for(int j=0;j<n;j++) p[j]=(i+j)%251;
            w.commit(n);
            i+=n;
        }
    });
    for (int i=0;i<total;) {
        int n;
        auto p=w.get(n);
        if (!p) { std::this_thread::yield(); continue; }
        assert(n>=188);
        for (int j=0;j<188;j++) assert(p[j]==(i+j)%251);
        p[0]=255;
        w.del(0);
        assert(w.get(n)[0]==255);
        w.del(188);
        i+=188;
    }
    producer.join();
    assert(!w.available() && w.maintain() && !pool.extra);
    puts("PASS 800000 concurrent packets, wraps and Skip(0)");
}
