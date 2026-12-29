#pragma once

// Data includes the first (already processed) packet. Never read beyond
// the contiguous offer or hold back a partial group for the next read.
inline int RecorderRun(const unsigned char *data, int available, int freeBytes)
{
  const int packet = 188;
  int limit = available < freeBytes ? available : freeBytes;
  if (limit > 32*packet) limit = 32*packet;
  int n = 0;
  while (n+packet <= limit) {
    const unsigned char *p = data+n;
    if (p[0] != 0x47 || (p[1] & 0x80) || (p[3] & 0xf0) != 0x10 ||
        ((p[1]^data[1]) & 0x1f) || p[2] != data[2])
      break;
    n += packet;
  }
  return n > packet ? n : packet;
}
