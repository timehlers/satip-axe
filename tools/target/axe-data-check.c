// SPDX-License-Identifier: GPL-2.0-only
/* Build with -D__user= -I$KERNEL/include/uapi/mtd (6.12 MEMREAD ABI). */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <mtd-abi.h>

enum { BASE = 0x4420000, END = 0x8000000, BLOCK = 131072, PAGE = 2048,
       LIMIT = END - 4 * BLOCK, TABLE_BYTES = END / BLOCK / 4 };
static unsigned char buf[BLOCK], spare[64];

static int fetch(int fd, unsigned addr, int table, unsigned *corrected)
{
    unsigned size = table ? PAGE : BLOCK;
    struct mtd_read_req req = {
        .start = addr - BASE, .len = size, .usr_data = (uintptr_t)buf,
        .mode = MTD_OPS_PLACE_OOB, .ooblen = table ? sizeof spare : 0,
        .usr_oob = table ? (uintptr_t)spare : 0,
    };
    if (ioctl(fd, MEMREAD, &req) < 0 && errno != EUCLEAN) {
        fprintf(stderr, "MEMREAD NAND=%08x: %s\n", addr, strerror(errno));
        return -1;
    }
    if (req.len != size || req.ooblen != (table ? sizeof spare : 0) ||
        req.ecc_stats.uncorrectable_errors) {
        fprintf(stderr, "incomplete or uncorrectable NAND=%08x\n", addr);
        return -1;
    }
    *corrected += req.ecc_stats.corrected_bitflips;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 1) {
        fprintf(stderr, "Usage: %s (read-only NAND data check)\n", argv[0]);
        return 2;
    }
    struct mtd_info_user m;
    unsigned char table[2][TABLE_BYTES] = {{0}};
    unsigned version[2] = {0}, seen[2] = {0};
    unsigned corrected = 0, blocks = 0, skipped = 0, failed = 0, affected = 0;
    int fd = open("/dev/mtd4ro", O_RDONLY);
    if (fd < 0 || ioctl(fd, MEMGETINFO, &m)) {
        perror("/dev/mtd4ro");
        return 1;
    }
    if (m.size != END - BASE || m.erasesize != BLOCK || m.writesize != PAGE ||
        m.oobsize != sizeof spare || (m.flags & MTD_WRITEABLE)) {
        fputs("Unexpected NAND geometry or access flags\n", stderr);
        return 1;
    }
    /* Reserved blocks may be reported bad by the kernel. Read only the
     * first page for ST signatures. Never print data or arbitrary OOB. */
    for (unsigned a = LIMIT; a < END; a += BLOCK) {
        unsigned flips = 0;
        if (fetch(fd, a, 1, &flips))
            return 1;
        int i = !memcmp(spare + 8, "Bbt0", 4) ? 0 :
                !memcmp(spare + 8, "1tbB", 4) ? 1 : -1;
        if (i < 0)
            continue;
        seen[i]++;
        version[i] = spare[12];
        memcpy(table[i], buf, TABLE_BYTES);
        printf("BBT %s NAND=%08x version=%u corrected=%u\n",
               i ? "mirror" : "primary", a, version[i], flips);
    }
    if (seen[0] != 1 || seen[1] != 1 || version[0] != version[1] ||
        memcmp(table[0], table[1], TABLE_BYTES)) {
        fputs("BBT copies missing, ambiguous or different\n", stderr);
        return 1;
    }
    for (unsigned a = BASE; a < LIMIT; a += BLOCK) {
        long long pos = a - BASE;
        unsigned b = a / BLOCK;
        int bad = ioctl(fd, MEMGETBADBLOCK, &pos);
        int marked = ((table[0][b / 4] >> (2 * (b % 4))) & 3) != 3;
        if (bad < 0 || !!bad != marked) {
            fprintf(stderr, "Bad block check failed NAND=%08x\n", a);
            return 1;
        }
        if (bad) {
            skipped++;
            continue;
        }
        unsigned before = corrected;
        if (fetch(fd, a, 0, &corrected))
            failed++;
        else
            blocks++;
        affected += corrected != before;
    }
    close(fd);
    printf("data BBT=match read_blocks=%u bad_skipped=%u corrected=%u "
           "affected_blocks=%u failed_blocks=%u\n",
           blocks, skipped, corrected, affected, failed);
    return failed != 0;
}
