#pragma once
#include <atomic>
#include <cstdint>

// Writers hold the filter map mutex. A positive always takes the normal
// locked path; untracked adapters must never produce a false negative.
class FilterPids {
  std::atomic<uint32_t> bits[4][256];
public:
  FilterPids() { clear(); }
  void clear() {
    for (auto &row : bits)
      for (auto &word : row) word.store(0, std::memory_order_release);
  }
  void set(unsigned ad, unsigned pid, bool present) {
    if (ad >= 4 || pid >= 8192) return;
    auto &word = bits[ad][pid >> 5];
    uint32_t mask = uint32_t(1) << (pid & 31);
    uint32_t old = word.load(std::memory_order_relaxed);
    word.store(present ? old | mask : old & ~mask, std::memory_order_release);
  }
  bool possible(unsigned ad, unsigned pid) const {
    return ad >= 4 || pid >= 8192 ||
      (bits[ad][pid >> 5].load(std::memory_order_acquire) & (uint32_t(1) << (pid & 31)));
  }
};
