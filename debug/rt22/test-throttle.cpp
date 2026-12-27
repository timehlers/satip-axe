#include <cassert>
#include <cstdio>
#include <random>
#define dsyslog(...) ((void)0)
#include "thresholds.inc"

struct Throttle {
    bool active = false;
    unsigned calls = 0;
    bool Active() const { return active; }
    void Activate() { calls++; active = true; }
    void Release() { calls++; active = false; }
};

struct cRingBuffer {
    Throttle throttle;
    Throttle *ioThrottle = &throttle;
    int lastPercent = 0, maxFill = 0;
    int Size() const { return 10001; }
    void UpdatePercentage(int);
    void Reference(int);
};
#include "reference.inc"
#include "candidate.inc"

int main()
{
    cRingBuffer old, fast;
    std::mt19937 rng(188);
    unsigned transitions = 0;
    for (int i=0; i<120000; ++i) {
        int fill = i<=10000 ? i : i<=20000 ? 20000-i : rng()%10001;
        bool before = old.throttle.active;
        old.Reference(fill);
        fast.UpdatePercentage(fill);
        transitions += old.throttle.active != before;
        assert(old.throttle.active == fast.throttle.active);
        assert(old.maxFill == fast.maxFill && old.lastPercent == fast.lastPercent);
        assert(fast.throttle.calls == transitions);
    }
    printf("PASS throttle: 120000 fills, calls %u -> %u\n",old.throttle.calls,fast.throttle.calls);
}
