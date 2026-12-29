#pragma once
/* FLEX4 single-batch subset. Positive submit result: (id << 2) | 1.
 * Collection replaces the input ID with one whole batch, returning 1. */
#define AXE_WAIT _IO('X', 20)
#define AXE_TRY _IO('X', 21)
#define AXE_ENQUEUE_ONE _IOW('X', 22, unsigned char[AXE_BATCH_BYTES])
