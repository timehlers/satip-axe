#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <random>
using uchar = unsigned char;
struct cRingBufferLinear {
    std::atomic<int> head{0}, tail{0};
    int margin, size, fill = -1, signals = 0, waits = 0;
    bool statistics = true;
    uchar buffer[2048]{};
    int Size() const { return size; }
    void UpdatePercentage(int v) { fill = v; }
    void EnableGet() { signals++; }
    void WaitForPut() { waits++; }
    int Put(const uchar *, int);
    int Reference(const uchar *, int);
};
#include "put-original.inc"
#include "put-test.inc"

int main()
{
    std::mt19937 rng(188);
    uchar data[2048];
    cRingBufferLinear ref, test;
    for (int i=0; i<100000; ++i) {
        int size=2+rng()%2047, margin=rng()%(size/2+1);
        int h=margin+rng()%(size-margin), t=rng()%size;
        if (t<margin && h>=t) h=margin;
        ref.size=test.size=size;
        ref.margin=test.margin=margin;
        ref.head=test.head=h;
        ref.tail=test.tail=t;
        ref.statistics=test.statistics=i%2;
        int len=i%3==0 ? 188 : i%3==1 ? size-h : rng()%2049;
        for (int j=0;j<len;j++) data[j]=i+j;
        int a=ref.Reference(data,len), b=test.Put(data,len);
        assert(a==b && ref.head==test.head && ref.tail==test.tail);
        assert(ref.fill==test.fill && ref.waits==test.waits && ref.signals==test.signals);
        assert(!memcmp(ref.buffer,test.buffer,sizeof(test.buffer)));
    }
    puts("PASS 100000 ring writes: wrap, partial, full, payload and statistics");
}
