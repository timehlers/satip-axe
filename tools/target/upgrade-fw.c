// SPDX-License-Identifier: GPL-2.0-only
/* IDL4K firmware slots only. Never change the boot environment. */
#define _GNU_SOURCE
#include <err.h>
#include <fcntl.h>
#include <errno.h>
#include <mtd-abi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/file.h>
#include <sys/sysmacros.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>
#include "nand-maintenance.h"

enum { SLOT = 0x2000000, BLOCK = 131072, PAGE = 2048 };

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0]<<24 | p[1]<<16 | p[2]<<8 | p[3];
}

/* Hash the same in-memory bytes we validate, not a second file open. */
static void check_hash(const uint8_t *image, size_t size, const char *expected)
{
    int input[2], output[2], status;
    char digest[65] = {0};
    if (pipe(input) || pipe(output))
        err(1, "pipe");
    pid_t pid = fork();
    if (pid < 0)
        err(1, "fork");
    if (!pid) {
        close(input[1]);
        close(output[0]);
        if (dup2(input[0], 0) < 0 || dup2(output[1], 1) < 0)
            _exit(126);
        execl("/usr/bin/sha256sum", "sha256sum", (char *)NULL);
        _exit(127);
    }
    close(input[0]);
    close(output[1]);
    while (size) {
        ssize_t n = write(input[1], image, size);
        if (n <= 0)
            err(1, "sha256sum input");
        image += n;
        size -= n;
    }
    close(input[1]);
    FILE *result = fdopen(output[0], "r");
    if (!result || fread(digest, 1, 64, result) != 64 ||
        waitpid(pid, &status, 0) != pid || status || strcmp(digest, expected))
        errx(1, "SHA256 mismatch or sha256sum failed");
    fclose(result);
}

static size_t check_image(const char *path, const char *hash, uint8_t **verified)
{
    struct stat st;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0 || fstat(fd, &st))
        err(1, "%s", path);
    if (!S_ISREG(st.st_mode) || st.st_size <= 64 || st.st_size > SLOT)
        errx(1, "expected regular firmware file <= 32 MiB");
    size_t size = st.st_size;
    FILE *mem = fopen("/proc/meminfo", "r");
    char line[256];
    unsigned avail = 0;
    if (!mem) err(1, "meminfo");
    while (fgets(line, sizeof line, mem))
        if (sscanf(line, "MemAvailable: %u kB", &avail) == 1) break;
    fclose(mem);
    if (avail < (size+1023)/1024 + 32768) errx(1, "insufficient RAM");
    uint8_t *image = malloc(size);
    FILE *src = fdopen(fd, "rb");
    if (!image || !src || fread(image, 1, size, src) != size ||
        fgetc(src) != EOF || ferror(src))
        errx(1, "cannot read complete image");
    fclose(src);
    check_hash(image, size, hash);
    uint8_t header[64];
    memcpy(header, image, sizeof(header));
    memset(header+4, 0, 4);
    if (be32(image) != 0x27051956 || crc32(0, header, 64) != be32(image+4) ||
        be32(image+12) != size-64 || be32(image+16) != 0x81000000 ||
        be32(image+20) != 0x81001000 || be32(image+28) != 0x05090201 ||
        memcmp(image+32, "AXE NAND IDL4K ", 15))
        errx(1, "wrong IDL4K uImage header, CRC, size or addresses");
    if (crc32(0, image+64, size-64) != be32(image+24))
        errx(1, "payload CRC mismatch");

    static uint8_t buf[65536];
    z_stream z = { .next_in = image+64, .avail_in = size-64 };
    if (inflateInit2(&z, 16+MAX_WBITS) != Z_OK)
        errx(1, "gzip init failed");
    int rc;
    do {
        z.next_out = buf;
        z.avail_out = sizeof(buf);
        rc = inflate(&z, Z_NO_FLUSH);
        if (z.total_out < 28 || (z.total_out <= sizeof(buf) &&
            memcmp(buf+24, "\x20\x3f\x45\x53", 4)) || z.total_out >= 0x3000000)
            errx(1, "wrong SH32 marker or unsafe RAM extent");
    } while (rc == Z_OK);
    if (rc != Z_STREAM_END || z.avail_in || z.total_out < 4098)
        errx(1, "invalid gzip stream, entry or trailing bytes");
    printf("Image %.32s bytes=%zu raw=%lu SHA256 CRCs gzip SH32 OK\n",
           (char *)image+32, size, z.total_out);
    inflateEnd(&z);
    *verified = image;
    return size;
}

static void verify_slot(int fd, unsigned base, const uint8_t *image, size_t size,
                        const uint8_t *bad)
{
    uint8_t page[PAGE];
    size_t logical = 0;
    unsigned failed = 0, corrected = 0, different = 0;
    for (unsigned pos = 0; pos < SLOT && logical < size; pos += PAGE) {
        if (bad[pos / BLOCK])
            continue;
        struct mtd_read_req req = {
            .start = pos, .len = PAGE, .usr_data = (uintptr_t)page,
            .mode = MTD_OPS_PLACE_OOB
        };
        int rc = ioctl(fd, MEMREAD, &req);
        if (rc < 0 && errno != EBADMSG &&
            !(errno == EUCLEAN && req.ecc_stats.corrected_bitflips))
            err(1, "MEMREAD at NAND=%08x", base + pos);
        corrected += req.ecc_stats.corrected_bitflips;
        if (req.len != PAGE || req.ecc_stats.uncorrectable_errors ||
            (rc < 0 && errno == EBADMSG)) {
            if (++failed <= 8)
                printf("Unreadable NAND=%08x logical=%08zx\n", base + pos, logical);
        } else {
            /* Compare the exact hashed image plus erased padding on the last page. */
            for (size_t i = 0; i < PAGE; ++i) {
                if (page[i] != (logical+i < size ? image[logical+i] : 0xff)) {
                    if (!different++)
                        printf("First mismatch NAND=%08zx logical=%08zx\n",
                               base + pos + i, logical + i);
                    break;
                }
            }
        }
        logical += PAGE;
    }
    printf("Readback bytes=%zu different_pages=%u corrected=%u failed_pages=%u\n",
           logical, different, corrected, failed);
    if (logical < size || different || failed || corrected)
        errx(1, "readback failed or corrected ECC; do not boot this slot");
}

enum action { CHECK, VERIFY, PLAN, WRITE };

static int has_value(const char *path, const char *expected)
{
    char line[128];
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int ok = fgets(line, sizeof(line), f) && !strcmp(line, expected);
    fclose(f);
    return ok;
}

static void maintenance(void)
{
    if (!has_value("/sys/module/axe_flex_ro/parameters/all_rw", "Y\n"))
        errx(1, "need all_rw=Y");
    if (!maintenance_ready()) errx(1, "need healthy FLEX, watchdog off and no pending reboot");
    if (access("/etc/axe-usb-test", R_OK)) errx(1, "boot a recovery USB image first");
    {
        FILE *live = fopen("/proc/axe_live", "r");
        unsigned enabled, filters;
        if (!live || fscanf(live, "%u %*d %u", &enabled, &filters) != 2 || enabled || filters)
            errx(1, "stop minisatip and DVB LIVE before maintenance");
        fclose(live);
    }
    FILE *f;
    char line[512];
    int ro = 0;
    f = fopen("/proc/mounts", "r");
    if (!f)
        err(1, "mounts");
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "mtd:nand-data /mnt/data jffs2 ro,") == line)
            ro++;
        if (strstr(line, "mtdblock") || strstr(line, "nand-fw"))
            errx(1, "unexpected MTD mount");
    }
    if (ferror(f))
        errx(1, "cannot inspect mounts");
    fclose(f);
    if (ro != 1)
        errx(1, "BLOCKED: maintenance conditions not met");
}

static void program(int fd, const uint8_t *image, size_t size)
{
    for (unsigned pos = 0; pos < SLOT; pos += BLOCK) {
        struct erase_info_user req = { .start = pos, .length = BLOCK };
        if (ioctl(fd, MEMERASE, &req))
            err(1, "erase failed at %08x; do not reboot", pos);
    }
    uint8_t page[PAGE];
    for (size_t pos = 0; pos < size; pos += PAGE) {
        size_t n = size-pos < PAGE ? size-pos : PAGE;
        memcpy(page, image+pos, n);
        memset(page+n, 0xff, PAGE-n);
        if (pwrite(fd, page, PAGE, pos) != PAGE)
            errx(1, "program failed at %08zx; do not reboot", pos);
    }
}

static int expected_device(int fd, unsigned slot, int readonly)
{
    struct stat st;
    return !fstat(fd, &st) && S_ISCHR(st.st_mode) &&
           st.st_rdev == makedev(90, 2*(slot+1) + readonly);
}

static void check_slot(unsigned slot, size_t size, const uint8_t *image, enum action action)
{
    char path[80], name[32];
    unsigned offset;
    struct mtd_info_user m;
    snprintf(path, sizeof(path), "/sys/class/mtd/mtd%u/name", slot+1);
    FILE *f = fopen(path, "r");
    if (!f || fscanf(f, "%31s", name) != 1 ||
        strcmp(name, slot == 1 ? "nand-fw1" : "nand-fw2"))
        errx(1, "wrong or missing %s", path);
    fclose(f);
    snprintf(path, sizeof(path), "/sys/class/mtd/mtd%u/offset", slot+1);
    f = fopen(path, "r");
    if (!f || fscanf(f, "%u", &offset) != 1 ||
        offset != (slot == 1 ? 0x420000u : 0x2420000u))
        errx(1, "wrong or missing %s", path);
    fclose(f);
    snprintf(path, sizeof(path), "/dev/mtd%uro", slot+1);
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        err(1, "%s", path);
    if (!expected_device(fd, slot, 1))
        errx(1, "unexpected readback device %s", path);
    if (ioctl(fd, MEMGETINFO, &m))
        err(1, "%s", path);
    if (m.type != MTD_NANDFLASH || m.size != SLOT || m.erasesize != BLOCK ||
        m.writesize != PAGE || m.oobsize != 64)
        errx(1, "unexpected NAND geometry");
    unsigned bad = 0;
    uint8_t skipped[SLOT / BLOCK];
    for (long long pos = 0; pos < SLOT; pos += BLOCK) {
        int rc = ioctl(fd, MEMGETBADBLOCK, &pos);
        if (rc < 0)
            err(1, "MEMGETBADBLOCK");
        skipped[pos / BLOCK] = !!rc;
        bad += !!rc;
    }
    unsigned usable = SLOT - bad * BLOCK;
    size_t padded = (size + PAGE - 1) / PAGE * PAGE;
    printf("%s %s offset=%08x bad=%u usable=%u padded=%zu\n",
           name, path, offset, bad, usable, padded);
    if (padded > usable)
        errx(1, "insufficient good blocks");
    if (action >= PLAN) {
        if (bad || !(m.flags & MTD_WRITEABLE))
            errx(1, "unexpected MTD device, read-only or bad blocks");
        printf("Plan %s: erase %u blocks, program %zu pages, verify %zu bytes\n",
               name, SLOT/BLOCK, padded/PAGE, padded);
        maintenance();
        if (action == WRITE) {
            snprintf(path, sizeof(path), "/dev/mtd%u", slot+1);
            int out = open(path, O_RDWR | O_NOFOLLOW);
            if (out < 0 || !expected_device(out, slot, 0) || flock(out, LOCK_EX | LOCK_NB))
                errx(1, "cannot lock expected target %s", path);
            char answer[32], expected[32];
            snprintf(expected, sizeof expected, "ERASE-fw%u\n", slot);
            printf("Boot slot unknown. Confirm independent recovery and stable power.\n"
                   "Type ERASE-fw%u to destroy nand-fw%u: ", slot, slot);
            fflush(stdout);
            if (!isatty(0) || !isatty(1) || !fgets(answer, sizeof answer, stdin) ||
                strcmp(answer, expected)) errx(1, "cancelled before erase");
            maintenance();
            puts("Starting erase; keep power on until verification completes");
            fflush(stdout);
            sigset_t set;
            sigfillset(&set);
            if (sigprocmask(SIG_BLOCK, &set, NULL) || mark_scan_stale())
                err(1, "maintenance guard");
            program(out, image, size);
            verify_slot(fd, offset, image, size, skipped);
            if (close(out))
                err(1, "close target");
            maintenance();
        }
    } else if (action == VERIFY) {
        verify_slot(fd, offset, image, size, skipped);
    }
    close(fd);
}

int main(int argc, char **argv)
{
    enum action action = CHECK;
    if (argc > 1 && !strcmp(argv[1], "verify")) action = VERIFY;
    if (argc > 1 && !strcmp(argv[1], "plan")) action = PLAN;
    if (argc > 1 && !strcmp(argv[1], "write")) action = WRITE;
    if (action != CHECK) {
        argc--;
        argv++;
    }
    if (argc != 4 || (action == CHECK ? strcmp(argv[1], "image") :
        (strcmp(argv[1], "fw1") && strcmp(argv[1], "fw2"))) || strlen(argv[3]) != 64 ||
        strspn(argv[3], "0123456789abcdef") != 64)
        errx(2, "usage: upgrade-fw verify|plan|write fw1|fw2 FILE SHA256 or image FILE SHA256");
    uint8_t *image;
    size_t size = check_image(argv[2], argv[3], &image);
    if (strcmp(argv[1], "image") && nand_lock() < 0) return 1;
    if (action >= PLAN) {
        int ctl = open("/var/run/axe-satip/control.lock",
                       O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (ctl < 0 || flock(ctl, LOCK_EX | LOCK_NB))
            err(1, "cannot lock SAT>IP service");
    }
    if (strcmp(argv[1], "image"))
        check_slot(argv[1][2]-'0', size, image, action);
    free(image);
    puts(action == WRITE ? "PASS programmed and verified; no reboot" :
         action == VERIFY ? "PASS read-only verify" : "PASS read-only preflight; no flash writes");
    return 0;
}
