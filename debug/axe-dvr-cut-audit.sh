#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise production flush decisions, not actual locking or concurrent I/O.
set -eu
cd "$(dirname "$0")/../kernel/drivers"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^static bool axe_dvr_flush_locked(/,$p' quad-dvr.h > "$tmp/cut.h"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -I"$tmp" -x c -o "$tmp/test" - <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/types.h>
typedef unsigned u32;
struct dvb_ringbuffer { bool data, error; ssize_t bytes; };
struct dmxdev { bool mutex, exit, may_do_mmap; struct dvb_ringbuffer dvr_buffer; };
static struct axe_dmx { bool reading, reader; struct dmxdev dev; } streams[4];
static bool mutex_trylock(bool *lock)
{
    if (*lock) return false;
    return *lock = true;
}
#define mutex_unlock(l) (*(l)=false)
#define READ_ONCE(x) (x)
#define spin_lock_irqsave(l,f) ((f)=0)
#define spin_unlock_irqrestore(l,f) ((void)(f))
#define dvb_ringbuffer_avail(b) ((b)->bytes)
#define dvb_ringbuffer_flush(b) ((b)->bytes=0)
#define pr_notice printf
#define pool_drop(s) ((void)(s))
#include "cut.h"
int main(void)
{
    struct axe_dmx *s = &streams[0];
    s->reader = s->dev.dvr_buffer.data = true;
    for (int i=0; i<4; i++) {
        s->reading = i==1;
        s->dev.mutex = i==2;
        ssize_t before = 188*4 - (i==3);
        s->dev.dvr_buffer.bytes = before;
        axe_dvr_cut(0, i+1);
        assert(s->reading == (i==1) && s->dev.mutex == (i==2));
        assert(s->dev.dvr_buffer.bytes == (i ? before : 0));
        printf("model remaining=%zd\n", s->dev.dvr_buffer.bytes);
    }
}
C
"$tmp/test"
