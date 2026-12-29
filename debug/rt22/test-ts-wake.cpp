#include <cassert>
#include <cstdio>
using uchar = unsigned char;
struct cRingBuffer {
  int getThreadTid = 0;
  cRingBuffer(int, bool) {}
  virtual void Clear() = 0;
  virtual int Available() = 0;
  void UpdatePercentage(int) {}
  void EnableGet() {}
  void WaitForGet() {}
};
struct cThread { static int ThreadId() { return 1; } };
static void (*onWait)();
static int signals;
struct cCondWait {
  void Wait(int ms) { assert(ms == 100); onWait(); }
  void Signal() { signals++; }
};
static int safe_read(int, uchar *, int n) { return n; }
static void isyslog(const char *, ...) {}
static void esyslog(const char *, ...) {}
#include "ts-vdr.h"

int main() {
  tsPool.extra.store(TsPool::Steps); // force full at the base, not the limit
  static cPooledTS q(1);
  assert(q.Valid() && q.Read(0) == TsPool::Base);
  int n;
  assert(q.Get(n) && n == TsPool::Base);
  q.Del(188);
  assert(!signals && q.Read(0) == 188);
  onWait = [] {
    q.Del(0);
    assert(!signals);
    q.Del(188);
    q.Del(188);
    assert(signals == 1);
  };
  assert(q.Read(0) == -1 && errno == EAGAIN);
  assert(q.Read(0) == 376 && signals == 1);
  puts("PASS pooled TS full, single wake, refill");
}
