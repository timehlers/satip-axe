#include "batch-copy.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    _Alignas(4) unsigned char src[200], dst[200], ref[200];
    for (unsigned i = 0; i < sizeof src; ++i)
        src[i] = (unsigned char)(i * 73 + 19);
    for (unsigned s = 4; s < 8; ++s)
        for (unsigned d = 4; d < 8; ++d)
            for (unsigned n = 0; n <= 184; ++n) {
                memset(dst, 0xa5, sizeof dst);
                memset(ref, 0xa5, sizeof ref);
                memcpy(ref + d, src + s, n);
                payload_copy(dst + d, src + s, n);
                assert(!memcmp(dst, ref, sizeof dst));
                memset(dst, 0xa5, sizeof dst);
                memset(ref + d + n, 0, 184 - n);
                fill_slot(dst + d, src + s, n);
                assert(!memcmp(dst, ref, sizeof dst));
            }
    puts("PASS copy and padding 0..184, all alignments and guards");
}
