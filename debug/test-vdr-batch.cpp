// Link with the SH4 VDR objects using -Wl,--wrap=main.
#include "remux.h"
#include <cassert>
#include <vector>

struct Result {
    std::vector<int> frames;
    int bytes = 0, calls = 0, errors = 0;
};

static Result analyze(const std::vector<uchar> &ts, int type, bool batch)
{
    cFrameDetector detector(256, type);
    Result r;
    while (r.bytes < (int)ts.size()) {
        int n = detector.Analyze(ts.data() + r.bytes, ts.size() - r.bytes, true, batch);
        if (!n) break;
        assert(n > 0 && n % TS_SIZE == 0);
        if (detector.Synced()) {
            bool errors, missing;
            if (detector.NewFrame(errors, missing)) {
                r.frames.push_back(r.bytes);
                r.frames.push_back(detector.IndependentFrame());
                r.frames.push_back(errors);
                r.frames.push_back(missing);
            }
            r.calls++;
        }
        r.bytes += n;
    }
    r.errors = detector.Errors();
    return r;
}

extern "C" int __wrap_main(int argc, char **argv)
{
    assert(argc == 2);
    std::vector<uchar> ts;
    uchar packet[TS_SIZE];
    while (fread(packet, 1, TS_SIZE, stdin) == TS_SIZE)
        ts.insert(ts.end(), packet, packet + TS_SIZE);
    assert(!ferror(stdin) && ts.size() > 1000 * TS_SIZE);
    for (int corrupt = 0; corrupt <= 1; ++corrupt) {
        if (corrupt) {
            size_t i = ts.size() / TS_SIZE / 2 * TS_SIZE;
            while (i < ts.size() && TsPid(&ts[i]) != 256) i += TS_SIZE;
            assert(i < ts.size());
            ts[i+3] ^= 1;
        }
        Result base = analyze(ts, atoi(argv[1]), false);
        Result batch = analyze(ts, atoi(argv[1]), true);
        printf("frames=%zu errors=%d calls=%d -> %d\n", base.frames.size()/4,
               base.errors, base.calls, batch.calls);
        assert(base.frames.size() > 40 && base.frames == batch.frames);
        assert(base.bytes == batch.bytes && base.errors == batch.errors);
        assert((base.errors > 0) == bool(corrupt) && batch.calls < base.calls);
    }
    return 0;
}
