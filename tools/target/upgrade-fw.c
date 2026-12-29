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
#include <sys/mount.h>
#include <sys/file.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>
#include "nand-maintenance.h"
#include "nand-watchdog.h"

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

static int read_boot_default(void);

static const char *confirmation(unsigned target, int saved)
{
    if ((saved != 1 && saved != 2) || (target != 1 && target != 2))
        errx(1, "unknown firmware slot; check U-Boot via serial");
    if (target == (unsigned)saved)
        return target == 1 ? "ERASE-DEFAULT-fw1" : "ERASE-DEFAULT-fw2";
    return target == 1 ? "ERASE-fw1" : "ERASE-fw2";
}

enum watchdog_policy { READ_ONLY, REQUIRE_OFF, REQUIRE_PAUSE };
static enum watchdog_policy policy = READ_ONLY;
static int pause_fd = -1;

static int upgrade_ready(void)
{
    if (policy == REQUIRE_OFF ||
        (policy == READ_ONLY && absent("/sys/module/axe_wdt_reset")))
        return maintenance_ready();
    if (!maintenance_checks()) return 0;
    if (!runtime_active())
        return blocked("Cannot confirm active AXE runtime watchdog and feeder.");
    if (policy == REQUIRE_PAUSE &&
        (!absent("/etc/axe-usb-wdt") || access(WDT_CTL, W_OK)))
        return blocked("Need standard firmware and AXE maintenance device for pause.");
    return 1;
}

/* Also used by err()/errx() exits during erase, programming or readback.
 * The kernel owns last-close recovery if the process dies unexpectedly. */
static void finish_pause(void)
{
    if (pause_fd < 0) return;
    int ctl = pause_fd;
    pause_fd = -1;
    if (resume_watchdog(ctl) || !confirm_feeder()) {
        warnx("watchdog recovery NOT confirmed; check axe-status, keep power on, do not reboot");
        _exit(1);
    }
    puts("Runtime watchdog rearmed and feeder ping confirmed.");
}

static void begin_pause(void)
{
    if (policy != REQUIRE_PAUSE) return;
    if (atexit(finish_pause)) errx(1, "cannot register watchdog recovery; no erase");
    pause_fd = pause_watchdog();
    if (pause_fd < 0)
        errx(1, "watchdog pause failed; no erase; check axe-status before continuing");
}

static void require_idle(void)
{
    if (!upgrade_ready()) errx(1, "maintenance checks failed");
    FILE *live = fopen("/proc/axe_live", "r");
    unsigned enabled, filters;
    if (!live || fscanf(live, "%u %*d %u", &enabled, &filters) != 2 || enabled || filters)
        errx(1, "stop streaming first: axe-satip stop");
    fclose(live);
}

static int maintenance(void)
{
    if (!has_value("/sys/module/axe_flex_ro/parameters/all_rw", "Y\n"))
        errx(1, "need all_rw=Y");
    require_idle();
    FILE *f;
    char line[512];
    f = fopen("/proc/mounts", "r");
    if (!f)
        err(1, "mounts");
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "mtdblock") || strstr(line, "nand-fw"))
            errx(1, "unexpected MTD mount");
    }
    if (ferror(f))
        errx(1, "cannot inspect mounts");
    fclose(f);
    int mounted = data_mount();
    if (mounted < 0)
        errx(1, "need a single NAND data JFFS2 mount on /mnt/data");
    return mounted;
}

static void prepare_data(void)
{
    if (data_mount() != 0) errx(1, "data mount changed; no erase");
    if (request_recheck(0)) exit(1);
    sync();
    if (mount(NULL, "/mnt/data", NULL,
              MS_REMOUNT | MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL))
        err(1, "cannot remount /mnt/data read-only; no erase");
    if (data_mount() != 1)
        errx(1, "cannot confirm read-only NAND data; no erase");
    puts("NAND recheck requested. /mnt/data is read-only during programming and verification.");
}

static void restore_data(void)
{
    if (mount(NULL, "/mnt/data", NULL,
              MS_REMOUNT | MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL))
        err(1, "firmware verified but cannot restore /mnt/data rw; check axe-data status");
    if (data_mount() != 0)
        errx(1, "firmware verified but /mnt/data rw not confirmed; check axe-data status");
    puts("Restored /mnt/data rw.");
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
        int saved = read_boot_default();
        const char *confirm = confirmation(slot, saved);
        if (slot == (unsigned)saved)
            fprintf(stderr, "WARNING: fw%u is the saved boot default and may be running.\n"
                    "A failed update can prevent normal boot. No automatic fallback.\n"
                    "Proceed only with a tested USB recovery stick and external backups.\n", slot);
        if (maintenance())
            errx(1, "DATA is read-only. Need writable DATA to queue a recheck. "
                 "If manually remounted for backup, run axe-data rw and retry. No erase.");
        puts("After confirmation: queue a NAND recheck, remount /mnt/data read-only and restore rw after verification.");
        printf("Plan %s: erase %u blocks, program %zu pages, verify %zu bytes\n",
               name, SLOT/BLOCK, padded/PAGE, padded);
        if (action == PLAN && policy == READ_ONLY && runtime_active())
            puts("Watchdog remains active. Write requires --pause-watchdog on standard firmware.");
        if (action == WRITE) {
            snprintf(path, sizeof(path), "/dev/mtd%u", slot+1);
            int out = open(path, O_RDWR | O_NOFOLLOW);
            if (out < 0 || !expected_device(out, slot, 0) || flock(out, LOCK_EX | LOCK_NB))
                errx(1, "cannot lock expected target %s", path);
            char answer[32], expected[32];
            snprintf(expected, sizeof expected, "%s\n", confirm);
            if (policy == REQUIRE_PAUSE)
                puts("Confirmation also authorizes pausing runtime supervision through readback.\n"
                     "A hung update has no automatic reset. Do not interrupt power.");
            printf("Confirm independent recovery and stable power. Boot selection will not change.\n"
                   "Type %s to destroy nand-fw%u: ", confirm, slot);
            fflush(stdout);
            if (!isatty(0) || !isatty(1) || !fgets(answer, sizeof answer, stdin) ||
                strcmp(answer, expected)) errx(1, "cancelled before erase");
            if (maintenance() != 0) errx(1, "data mount changed; no erase");
            if (policy == REQUIRE_PAUSE) {
                puts("Waiting up to 20 seconds for a fresh watchdog ping before maintenance.");
                fflush(stdout);
                if (!wait_for_ping(1)) errx(1, "no fresh watchdog ping; no erase");
            }
            sigset_t set;
            sigfillset(&set);
            if (sigprocmask(SIG_BLOCK, &set, NULL) || mark_scan_stale())
                err(1, "maintenance guard");
            prepare_data();
            if (maintenance() != 1) errx(1, "DATA not read-only; no erase");
            puts("Preparing erase; keep power on until verification completes");
            fflush(stdout);
            begin_pause();
            program(out, image, size);
            verify_slot(fd, offset, image, size, skipped);
            if (close(out))
                err(1, "close target");
            finish_pause();
            if (maintenance() != 1) errx(1, "unexpected DATA mount after verification");
            restore_data();
        }
    } else if (action == VERIFY) {
        verify_slot(fd, offset, image, size, skipped);
    }
    close(fd);
}

enum { SPI_BYTES = 0x200000, ENV_OFFSET = 0x80000, ENV_BYTES = 0x4000 };

/* Accept only the two known USB-first commands. A saved default does
 * not identify the image currently running from RAM. */
static int boot_slot(const uint8_t *env)
{
    uint32_t stored;
    memcpy(&stored, env, sizeof stored); /* little-endian SH4 */
    if (stored != crc32(0, env + 4, ENV_BYTES - 4))
        return 0;
    const char *p = (const char *)env + 4, *end = (const char *)env + ENV_BYTES;
    const char *cmd = NULL;
    while (p < end && *p) {
        const char *nul = memchr(p, 0, end - p);
        if (!nul) return 0;
        if (!strncmp(p, "bootcmd=", 8)) {
            if (cmd) return 0;
            cmd = p + 8;
        }
        p = nul + 1;
    }
    if (!cmd || p == end) return 0;
    for (int slot = 1; slot <= 2; slot++) {
        char normal[80], factory[80];
        snprintf(normal, sizeof normal, "run updatefw;nboot.jffs2 $load_addr fw%d-nand0", slot);
        snprintf(factory, sizeof factory, "run updatefw; nboot.jffs2 $load_addr fw%d-nand0;", slot);
        if (!strcmp(cmd, normal) || !strcmp(cmd, factory)) return slot;
    }
    return 0;
}

static void spi_read(uint8_t *data, const char *pass)
{
    int fd = open("/axe_spi_id.ko", O_RDONLY | O_NOFOLLOW);
    if (fd < 0 || syscall(SYS_finit_module, fd, pass, 0))
        err(1, "cannot load SPI reader");
    close(fd);
    FILE *f = fopen("/proc/axe_spi_snapshot", "rb");
    int ok = f && fread(data, 1, SPI_BYTES, f) == SPI_BYTES &&
             fgetc(f) == EOF && !ferror(f);
    if (f) fclose(f);
    if (syscall(SYS_delete_module, "axe_spi_id", O_NONBLOCK))
        err(1, "cannot unload SPI reader");
    if (!ok) errx(1, "SPI snapshot failed; no slot selected");
}

static int read_boot_default(void)
{
    char version[64], nim[80];
    FILE *f = fopen("/etc/axe-version", "r");
    if (!f || fscanf(f, "%63s", version) != 1) errx(1, "missing build version");
    fclose(f);
    snprintf(nim, sizeof nim, "%s-21504\n", version);
    if (!has_value("/sys/module/idl4k_nim/version", nim))
        errx(1, "need the DVB module matching this firmware build");
    require_idle();
    uint8_t *a = malloc(SPI_BYTES), *b = malloc(SPI_BYTES);
    if (!a || !b) err(1, "SPI buffers");
    sigset_t mask, previous;
    sigfillset(&mask);
    if (sigprocmask(SIG_BLOCK, &mask, &previous)) err(1, "block signals");
    spi_read(a, "pass=1");
    spi_read(b, "pass=2");
    if (sigprocmask(SIG_SETMASK, &previous, NULL)) err(1, "restore signals");
    if (memcmp(a, b, SPI_BYTES)) errx(1, "SPI reads differ; boot slot unknown");
    int slot = boot_slot(a + ENV_OFFSET);
    free(a);
    free(b);
    if (!slot) errx(1, "invalid SPI environment or unknown bootcmd; check U-Boot via serial");
    printf("Build %s: SPI reads match, environment CRC OK\n"
           "Saved NAND default: fw%d; other: fw%d. Running slot not detected.\n",
           version, slot, 3 - slot);
    return slot;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "show-boot-env")) {
        if (nand_lock() < 0) return 1;
        int ctl = open("/var/run/axe-satip/control.lock",
                       O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (ctl < 0 || flock(ctl, LOCK_EX | LOCK_NB))
            err(1, "cannot lock SAT>IP service");
        read_boot_default();
        puts("No flash writes.");
        return 0;
    }
    enum action action = CHECK;
    if (argc > 1 && !strcmp(argv[1], "verify")) action = VERIFY;
    if (argc > 1 && !strcmp(argv[1], "plan")) action = PLAN;
    if (argc > 1 && !strcmp(argv[1], "write")) action = WRITE;
    if (action != CHECK) {
        argc--;
        argv++;
    }
    if (action == WRITE) {
        policy = REQUIRE_OFF;
        if (argc == 5 && !strcmp(argv[4], "--pause-watchdog")) {
            policy = REQUIRE_PAUSE;
            argc--;
        }
    }
    if (argc != 4 || (action == CHECK ? strcmp(argv[1], "image") :
        (strcmp(argv[1], "fw1") && strcmp(argv[1], "fw2"))) || strlen(argv[3]) != 64 ||
        strspn(argv[3], "0123456789abcdef") != 64)
        errx(2, "usage: upgrade-fw show-boot-env | verify|plan fw1|fw2 FILE SHA256 | "
             "write fw1|fw2 FILE SHA256 [--pause-watchdog] | image FILE SHA256");
    uint8_t *image;
    size_t size = check_image(argv[2], argv[3], &image);
    if (strcmp(argv[1], "image") && nand_lock() < 0) return 1;
    if (action == WRITE && !absent("/sys/module/axe_rt"))
        errx(1, "RT offloader still loaded; no erase");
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
