#pragma once
#include <stdint.h>
#include <string.h>

/* A full, aligned payload can be copied as 46 words on SH4. Never
 * round up short payloads or assume alignment of a caller's TS buffer. */
static inline void payload_copy(unsigned char *dst, const unsigned char *src,
                                unsigned len)
{
    if (len == 184 && !(((uintptr_t)dst | (uintptr_t)src) & 3)) {
        typedef uint32_t word __attribute__((may_alias));
        word *out = (word *)dst;
        const word *in = (const word *)src;
        // Separate loads from their consumers. TS and staging never alias.
        for (unsigned i = 0; i < 44; i += 4) {
            word a = in[i], b = in[i+1], c = in[i+2], d = in[i+3];
            out[i] = a;
            out[i+1] = b;
            out[i+2] = c;
            out[i+3] = d;
        }
        word x = in[44], y = in[45];
        out[44] = x;
        out[45] = y;
        return;
    }
    if (len) memcpy(dst, src, len);
}

static inline void fill_slot(unsigned char *dst, const unsigned char *src,
                             unsigned len)
{
    payload_copy(dst, src, len);
    if (len < 184) memset(dst + len, 0, 184 - len);
}
