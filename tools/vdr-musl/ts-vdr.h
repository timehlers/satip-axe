#include "ts-pool.h"
static TsPool tsPool;

class cPooledTS : public cRingBuffer {
  TsWindow window;
  cCondWait space;
  std::atomic<int> waiting{0};
  int device;
  void Clear() override {} // private TS queue is destroyed on retune
  void Report(int old) {
    if (old != window.size())
      isyslog("AXE POOL device=%d MiB=%d->%d fill=%d extra_MiB=%d", device,
              old/TsPool::MiB, window.size()/TsPool::MiB, Available(), tsPool.extra.load()*4);
  }
public:
  cPooledTS(int d) : cRingBuffer(TsPool::Limit+1,true), window(tsPool), device(d) {}
  bool Valid() const { return window.valid(); }
  int Available() override { return window.available(); }
  bool Maintain() {
    int old=window.size();
    if (!window.maintain()) {
      if (errno==EAGAIN || errno==EINTR) return true;
      esyslog("AXE POOL device=%d madvise failed errno=%d",device,errno);
      return false;
    }
    Report(old);
    return true;
  }
  int Read(int fd) {
    int old=window.size(), n;
    uchar *p=window.reserve(n);
    Report(old);
    if (!n) {
      // Arm before rechecking the consumer tail. Signal is sticky even
      // when Del runs between the recheck and Wait.
      waiting.store(1);
      if (Available() >= window.size()) space.Wait(100);
      waiting.store(0);
      errno=EAGAIN;
      return -1;
    }
    int r=safe_read(fd,p,n);
    if (r>0) {
      window.commit(r);
      UpdatePercentage(Available());
      EnableGet();
    }
    return r;
  }
  uchar *Get(int &n) {
    if (!getThreadTid) getThreadTid=cThread::ThreadId();
    uchar *p=window.get(n);
    if (!p) WaitForGet();
    return p;
  }
  void Del(int count) {
    window.del(count);
    if (count > 0 && waiting.load() && waiting.exchange(0)) space.Signal();
  }
};
