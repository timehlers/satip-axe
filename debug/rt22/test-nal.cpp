#include <cassert>
#include <cstdint>
#include <cstdio>
#include <random>

constexpr int TS_SIZE = 188;
struct Payload {
    unsigned char *data;
    int index, length;
    #include "scan-tail.inc"
};

int main()
{
    unsigned char data[TS_SIZE*2];
    std::mt19937 rng(173);
    for (int j=0; j<100000; ++j) {
        for (auto &v:data) v=rng();
        int at=j%TS_SIZE;
        if (j%2) at=184+j%5;
        for (int k=0;k<4;k++) {
            int pos=at+k;
            data[pos+(pos>=188 ? 4 : 0)] = k==2 ? 1 : k==3 ? 0x65 : 0;
        }
        int length=j%3 ? sizeof(data) : rng()%sizeof(data)+1;
        Payload p{data,0,length};
        uint32_t scan=~0u, ref=scan;
        int i=0;
        while (i<length) {
            // Model a TS header skipped by the unchanged GetByte().
            if (i==188 && length>192) i=p.index=192;
            do {
                ref=(ref<<8)|data[i++];
            } while (i<length && i%TS_SIZE && (ref>>8)!=1);
            scan=(scan<<8)|data[p.index++];
            p.ScanNalTail(scan);
            assert(scan==ref && p.index==i);
        }
    }
    puts("PASS 100000 NAL scan comparisons");
}
