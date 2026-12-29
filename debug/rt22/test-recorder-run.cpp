// Exercise the patched dispatch loop and GetTSPacket with a bounded TS offer.
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <ctime>
#include <vector>
#include "recorder-run.h"
using std::min;
using uchar = unsigned char;
constexpr int TS_SIZE=188, MAXRECEIVERS=3, LIVEPRIORITY=0;
constexpr int TS_SCRAMBLING_TIME_OK=3, EIT_INJECTION_TIME=10;
int TsPid(uchar *p) { return ((p[1]&31)<<8) | p[2]; }
bool TsIsScrambled(uchar *p) { return p[3]&0xc0; }
struct Id {
  bool Valid() { return false; }
  int Sid() { return 0; }
  const char *ToString() { return ""; }
};
struct Relations {
  void SetChecked(Id,int) {}
  void SetDecrypt(Id,int) {}
} ChannelCamRelations;
struct cMutexLock { cMutexLock(int *) {} };
void isyslog(const char *, ...) {}
void dsyslog(const char *, ...) {}
struct cReceiver {
  time_t startScrambleDetection=0, lastScrambledPacket=0, scramblingTimeout=5;
  time_t startEitInjection=0, lastEitInjection=0;
  int space=32*188, pid=7;
  bool working=true;
  std::vector<int> lengths;
  bool WantsPid(int n) { return n==pid; }
  int RunSpace() { return working ? space : 0; }
  int Priority() { return 0; }
  Id ChannelID() { return {}; }
  void Receive(uchar *b,int n) {
    assert(TsPid(b)==pid);
    lengths.push_back(n);
  }
};
struct cCamSlot {
  bool post=false, filtered=false;
  int limit=32*188;
  bool PostRegistered() { return post; }
  void TsPostProcess(uchar *) {}
  int ClearLimit(int,int n) { return filtered ? 0 : min(n,limit); }
  int MasterSlotNumber() { return 0; }
  bool IsActivating() { return false; }
  void InjectEit(int) {}
  bool WantsTsData() { return true; }
  uchar *Decrypt(uchar *p,int &n) { n=188; return p; }
};
struct cTSBuffer {
  uchar data[33*188]{};
  int skip=0;
  uchar *Get(int *n=nullptr,bool=false) {
    if(n) *n=sizeof(data);
    return data;
  }
  void Skip(int n) { skip=n; }
};
struct cDevice {
  int mutexReceiver=0, running=2, runBytes=0;
  cReceiver *receiver[3]{};
  cCamSlot slot, *runSlot=nullptr;
  cTSBuffer buffer, *runBuffer=nullptr;
  bool Running() { return running-- > 0; }
  bool OpenDvr() { return true; }
  void CloseDvr() {}
  int DeviceNumber() { return 0; }
  void Lock() {}
  void Unlock() {}
  void Detach(cReceiver *) {}
  cCamSlot *CamSlot() { return &slot; }
  virtual bool GetTSPacket(uchar *&) = 0;
  void Action();
};
struct cDvbDevice : cDevice {
  bool checkTsBuffer=false;
  cTSBuffer *tsBuffer=&buffer;
  bool GetTSPacket(uchar *&) override;
};
#include "device-action.inc"

int main() {
  cDvbDevice d;
  auto b=d.buffer.data;
  for(int i=0;i<33;i++) {
    auto p=b+i*188;
    p[0]=0x47; p[1]=(i&1)*0x40; p[2]=7; p[3]=0x10+(i%16);
  }
  for(int n=0;n<33*188;n++) {
    int expected=std::max(1,min(32,n/188))*188;
    assert(RecorderRun(b,n,33*188)==expected);
    assert(RecorderRun(b,33*188,n)==expected);
  }
  for(int i=0;i<32;i++) {
    for(int mask : {0x01,0x180,0x101,0x201,0x320,0x380,0x340,0x330}) {
      auto &x=b[i*188+(mask>>8)];
      x ^= mask;
      assert(RecorderRun(b,33*188,33*188)==std::max(1,i)*188);
      x ^= mask;
    }
  }
  cReceiver rec,other;
  d.receiver[1]=&rec;
  auto check=[&](int packets) {
    d.running=2;
    rec.lengths.clear();
    d.Action();
    assert(rec.lengths.size()==1 && rec.lengths[0]==packets*188);
    assert(d.buffer.skip==packets*188);
  };
  check(32);
  d.slot.filtered=true; check(1);
  d.slot.filtered=false; d.slot.post=true; check(1);
  d.slot.post=false; d.slot.limit=3*188+187; check(3);
  rec.space=375; check(1);
  rec.space=376; check(2);
  rec.startScrambleDetection=time(nullptr); check(1);
  rec.startScrambleDetection=0; rec.startEitInjection=time(nullptr); check(1);
  rec.startEitInjection=0;
  d.receiver[0]=&other; check(1);
  d.receiver[0]=nullptr; d.receiver[2]=&other; check(1);
  assert(other.lengths==std::vector<int>({188,188}));
  other.pid=8; check(2);
  rec.working=false; check(1);
  puts("PASS recorder runs: capacity, headers, PID, filters, EIT, multiple receivers, Skip");
}
