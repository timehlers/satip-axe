#include <cassert>
#include <cstdio>
#include "filter-pids.h"
int main() {
  FilterPids f;
  for (int i=0; i<8192; ++i) {
    assert(!f.possible(3,i));
    f.set(3,i,true);
    assert(!f.possible(2,i));
  }
  for (int i=0; i<8192; i+=2) f.set(3,i,false);
  for (int i=0; i<8192; ++i) assert(f.possible(3,i) == (i%2 != 0));
  f.clear();
  assert(!f.possible(3,8191) && f.possible(4,1) && f.possible(0,8192));
  puts("PASS filter bitmap: all PIDs, shared words, adapter isolation, reset");
}
