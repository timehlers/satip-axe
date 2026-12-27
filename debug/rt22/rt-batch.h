#pragma once
/* Private ABI v1: local MR18 uint32 schedule, 32 lengths and 32 slots. */
#define AXE_BATCH_BYTES 6400
#ifdef AXE_ASYNC
#include <linux/ioctl.h>
#define AXE_CALL _IOWR('X', 1, unsigned char[AXE_BATCH_BYTES])
#endif
#define AXE_BATCH_NODE "axe_rt_batch_v1"
#ifndef __KERNEL__
#include "dvbcsa/dvbcsa.h"
#include "dvbcsa_bs.h"
struct axe_batch {
    struct dvbcsa_bs_key_s key;
    unsigned char len[32];
    unsigned char data[32][184];
};
_Static_assert(BS_BATCH_SIZE == 32 && sizeof(struct dvbcsa_bs_key_s) == 480 &&
               sizeof(struct axe_batch) == AXE_BATCH_BYTES, "incompatible RT ABI");
#endif
