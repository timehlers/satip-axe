#pragma once
#include <atomic>
#include <sys/mman.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

// Single producer and single consumer. Keep four 8 MiB reservations
// independent of the order in which the four DVB devices open.
class TsPool {
public:
  // The virtual ring must divide 2^32 so offsets survive counter wrap.
  enum { MiB = 1024*1024, Base = 8*MiB, Step = 4*MiB, Steps = 10,
         Limit = Base + Steps*Step, Ring = 64*MiB };
  static_assert(Ring >= Limit && !(Ring & (Ring-1)), "invalid TS ring");
  std::atomic<int> extra{0};
  bool acquire() {
    int n = extra.load();
    while (n < Steps)
      if (extra.compare_exchange_weak(n, n+1)) return true;
    return false;
  }
};

class TsWindow {
  TsPool &pool;
  int page, capacity = TsPool::Base;
  unsigned char *data = nullptr;
  std::atomic<unsigned> head{0}, tail{0};
  unsigned released = 0;
  int offered = 0;
  bool split = false;
public:
  TsWindow(TsPool &p) : pool(p), page(sysconf(_SC_PAGESIZE)) {
    if (page < 188 || TsPool::Ring % page) return;
    void *m = mmap(nullptr, TsPool::Ring + page, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m != MAP_FAILED) data = static_cast<unsigned char *>(m) + page;
  }
  ~TsWindow() {
    if (data) munmap(data-page, TsPool::Ring+page);
    pool.extra.fetch_sub((capacity-TsPool::Base)/TsPool::Step);
  }
  bool valid() const { return data != nullptr; }
  int size() const { return capacity; } // producer only
  int available() const { return int(head.load()-tail.load()); }

  // Only the producer discards pages. Del() publishes the last byte
  // consumed; never discard a page shared with unread or wrapped data.
  bool maintain() {
    unsigned t = tail.load(), h = head.load();
    int fill = int(h-t);
    unsigned end = t - t%page;
    if (end-released >= 256*1024 || (end!=released && fill==0)) {
      while (released != end) {
        unsigned off = released % TsPool::Ring;
        unsigned n = end-released;
        if (n > TsPool::Ring-off) n=TsPool::Ring-off;
        if (madvise(data+off,n,MADV_DONTNEED)) return false;
        released += n;
      }
    }
    while (capacity > TsPool::Base && fill <= capacity-TsPool::Step-2*TsPool::MiB) {
      capacity -= TsPool::Step;
      pool.extra.fetch_sub(1);
    }
    return true;
  }
  unsigned char *reserve(int &n) {
    unsigned h = head.load();
    int fill = int(h-tail.load());
    if (capacity < TsPool::Limit && fill >= capacity-TsPool::MiB && pool.acquire())
      capacity += TsPool::Step;
    unsigned off = h % TsPool::Ring;
    n = capacity-fill;
    if (n > int(TsPool::Ring-off)) n=TsPool::Ring-off;
    // A wrapped write must not overtake pages pending reclamation.
    int room = TsPool::Ring-int(h-released);
    if (n>room) n=room;
    return data+off;
  }
  void commit(int n) { head.store(head.load()+n); }
  unsigned char *get(int &n) {
    unsigned t = tail.load();
    int count = int(head.load()-t);
    if (count < 188) return nullptr;
    int off = t % TsPool::Ring, rest = TsPool::Ring-off;
    if (rest < 188) {
      // Preserve consumer edits across repeated Get/Skip(0).
      if (!split) memcpy(data-rest,data+off,rest);
      split = true;
      off = -rest;
    } else if (count>rest) count=rest;
    n = offered = count;
    return data+off;
  }
  void del(int n) {
    if (n<=0) return;
    if (n>offered) n=offered;
    offered-=n;
    unsigned t=tail.load()+n;
    if (t%TsPool::Ring <= TsPool::Ring-188) split=false;
    tail.store(t);
  }
};
