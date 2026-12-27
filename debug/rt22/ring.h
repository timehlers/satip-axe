#pragma once
#define RING_SLOTS 4u
#define RT_PROBE_READY 4u
#ifdef AXE_FEED
#define RT_QUEUED 8u
#define RT_PICKED 16u
#define RT_PROBE_MAX 0x07ffffffu
#define RT_PROBE_SHIFT 5
#else
#define RT_PROBE_MAX 0x1fffffffu
#define RT_PROBE_SHIFT 3
#endif
#define RING_STRIDE 8192u
#define RING_STOP 0xffffffffu
#define RING_ERROR 0xfffffffeu
#define RING_CMD 0x005a0001u
#define RING_OFFSET(seq) ((((seq)-1u) % RING_SLOTS) * RING_STRIDE)
