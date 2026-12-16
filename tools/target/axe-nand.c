// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <mtd/mtd-user.h>

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}

static uint32_t crc(uint32_t c, const uint8_t *p, size_t n)
{
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = (c >> 1) ^ (0xedb88320u & -(c & 1));
    }
    return c;
}

static int scan(const char *path, unsigned base, int pages)
{
    static uint8_t buf[131072];
    struct mtd_info_user m;
    struct mtd_ecc_stats start, end;
    uint32_t left = 0, expected = 0, sum = ~0u;
    unsigned skipped = 0, logical = 0, shown = 0, length = 0;
    int header = -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0 || ioctl(fd, MEMGETINFO, &m) || ioctl(fd, ECCGETSTATS, &start))
        goto fail;
    /* MTD_WRITEABLE describes the partition, not our O_RDONLY mtdNro fd. */
    if (m.type != MTD_NANDFLASH || m.size != 0x2000000 ||
        m.erasesize != sizeof buf || m.writesize != 2048) {
        errno = EINVAL;
        goto fail;
    }
    unsigned step = pages ? m.writesize : m.erasesize;
    struct mtd_ecc_stats prev = start;
    for (long long pos = 0; pos < m.size; pos += step) {
        if (!(pos % m.erasesize)) {
            int bad = ioctl(fd, MEMGETBADBLOCK, &pos);
            if (bad < 0) goto fail;
            if (bad) {
                skipped++;
                pos += m.erasesize - step;
                continue;
            }
        }
        if (pread(fd, buf, step, pos) != (ssize_t)step) {
            fprintf(stderr, "%s read at %08llx failed\n", path, pos);
            close(fd);
            return 2;
        }
        unsigned off = 0;
        if (header < 0) {
            uint32_t hcrc = be32(buf+4);
            memset(buf+4, 0, 4);
            length = left = be32(buf+12);
            expected = be32(buf+24);
            header = be32(buf) == 0x27051956 && ~crc(~0u, buf, 64) == hcrc &&
                     left && left <= m.size-64;
            off = 64;
        }
        if (pages) {
            if (ioctl(fd, ECCGETSTATS, &end)) goto fail;
            if (end.failed != prev.failed && shown++ < 16)
                printf("%s NAND=0x%08llx partition=0x%08llx logical=0x%08x "
                       "region=%s failed=%u\n", path, base+pos, pos, logical,
                       !header ? "unknown" : !logical ? "header+payload" :
                       !left ? "tail" : left < step ? "payload+tail" : "payload",
                       end.failed-prev.failed);
            prev = end;
        }
        logical += step;
        if (header && left) {
            unsigned n = left < step-off ? left : step-off;
            sum = crc(sum, buf+off, n);
            left -= n;
        }
    }
    if (ioctl(fd, ECCGETSTATS, &end)) goto fail;
    close(fd);
    int ok = header == 1 && !left && ~sum == expected;
    if (pages && header == 1)
        printf("%s length=%u remaining=%u expected=%08x actual=%08x\n",
               path, length, left, expected, ~sum);
    printf("%s bad_blocks=%u corrected=%u failed=%u header=%s payload=%s\n",
           path, skipped, end.corrected-start.corrected, end.failed-start.failed,
           header == 1 ? "OK" : "INVALID", header != 1 ? "unchecked" : ok ? "OK" : "BAD");
    return !ok || end.failed != start.failed;
fail:
    perror(path);
    if (fd >= 0) close(fd);
    return 2;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "probe")) {
        int fd = open("/axe_flex_ro.ko", O_RDONLY);
        if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) {
            perror("axe_flex_ro");
            return 1;
        }
        return 0;
    }
    if (argc == 2 && (!strcmp(argv[1], "check") || !strcmp(argv[1], "pages"))) {
        int pages = !strcmp(argv[1], "pages");
        int lock = open("/var/run/axe-nand.lock", O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
        if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) {
            perror("axe-nand lock");
            return 2;
        }
        int rc = scan("/dev/mtd2ro", 0x00420000, pages);
        rc |= scan("/dev/mtd3ro", 0x02420000, pages);
        return rc & 2 ? 2 : rc;
    }
    if (argc == 2 && !strcmp(argv[1], "mount")) {
        if (!mount("mtd:nand-data", "/mnt/data", "jffs2",
                   MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL))
            return 0;
        perror("nand-data");
        return 1;
    }
    fprintf(stderr, "usage: axe-nand probe|check|pages|mount\n");
    return 2;
}
