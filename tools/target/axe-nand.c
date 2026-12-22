// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <syslog.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <mtd/mtd-user.h>
#include "nand-maintenance.h"

#define WDT_DIR "/sys/module/axe_wdt_reset/parameters/"
#define WDT_CTL "/dev/axe-wdt-maintenance"
static int pause_requested, resume_failed;
static time_t pause_deadline;
static const char *target;

static int wdt_flag(const char *path, int expected)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int ok = fgetc(f) == expected && fgetc(f) == '\n';
    fclose(f);
    return ok;
}

static int runtime_active(void)
{
    int pid;
    FILE *f = fopen("/tmp/axe-runtime-wdt", "r");
    if (!f) return 0;
    int active = fscanf(f, "active pid=%d", &pid) == 1 && pid > 1 && !kill(pid, 0);
    fclose(f);
    return active && wdt_flag(WDT_DIR "runtime", 'Y') &&
           wdt_flag(WDT_DIR "armed", 'Y') && wdt_flag(WDT_DIR "paused", 'N');
}

static void recovery_advice(void)
{
    fprintf(stderr, "Check axe-status. Never kill the feeder or arm a watchdog by hand.\n"
            "If repair failed, do not reboot until the slot and recovery path are verified.\n"
            "After verifying the repair and a bootable recovery path, reboot the USB-WDT image\n"
            "or restore WATCHDOG_RUNTIME=\"yes\" in /etc/sysconfig/config and reboot a standard image.\n"
            "Verify armed=Y runtime=Y and increasing pings in two axe-status samples 20 s apart.\n");
}

static int repair_ready(void)
{
    if (!pause_requested && absent("/sys/module/axe_wdt_reset"))
        return maintenance_ready();
    if (!maintenance_checks()) return 0;
    if (!runtime_active() || access(WDT_CTL, W_OK)) {
        fprintf(stderr, "Cannot confirm a healthy, pausable AXE runtime watchdog. No erase.\n"
                "Boot the standard USB image (without -wdt) with WATCHDOG_RUNTIME=\"no\".\n"
                "Record the old setting first and restore it after maintenance.\n");
        recovery_advice();
        return 0;
    }
    if (!pause_requested) {
        fprintf(stderr, "Runtime watchdog active%s. A reset during erase could destroy a block.\n",
                absent("/etc/axe-usb-wdt") ? "" : " (forced by USB-WDT image)");
        if (target)
            fprintf(stderr, "For a temporary pause without reboot: axe-nand repair %s --pause-watchdog\n", target);
        else
            fprintf(stderr, "For a temporary pause use: axe-nand repair SLOT --pause-watchdog\n");
        fprintf(stderr, "No change yet. After REPAIR confirmation, supervision resumes after each block.\n"
                "Alternatively note the current setting, boot standard USB with WATCHDOG_RUNTIME=\"no\"\n"
                "in /etc/sysconfig/config, then restore the setting and original image after repair.\n");
        return 0;
    }
    return 1;
}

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

/* Older SH toolchain headers predate Linux 6.12's per-request ECC stats. */
#ifndef MEMREAD
struct mtd_read_req {
    uint64_t start, len, ooblen, usr_data, usr_oob;
    uint8_t mode, padding[7];
    struct { uint32_t uncorrectable_errors, corrected_bitflips, max_bitflips; } ecc_stats;
};
#define MEMREAD _IOWR('M', 26, struct mtd_read_req)
#endif

enum { PAGE = 2048, BLOCK = 131072, SLOT = 32*1024*1024, N = SLOT/BLOCK,
       DATA = 0x3b60000, DATA_BLOCKS = DATA/BLOCK };
static const uint8_t cleanmarker[] = { 0x85, 0x19, 3, 0x20, 8, 0, 0, 0 };
static const char *const paths[] = { "/dev/mtd2ro", "/dev/mtd3ro" };

struct plan {
    uint64_t corrected[N], failed[N], all_corrected[N];
    unsigned bad, bits, errors, image_bits, image_errors, blocks;
    unsigned length, expected, actual;
    int header, valid;
};

static int geometry(int fd)
{
    struct mtd_info_user m;
    return !ioctl(fd, MEMGETINFO, &m) && m.type == MTD_NANDFLASH &&
           m.size == SLOT && m.erasesize == BLOCK && m.writesize == PAGE && m.oobsize == 64;
}

static int read_page(int fd, unsigned pos, uint8_t *data, uint8_t *oob,
                     unsigned *bits, unsigned *errors)
{
    struct mtd_read_req r = {
        .start = pos, .len = PAGE, .usr_data = (uintptr_t)data,
        .ooblen = oob ? 64 : 0, .usr_oob = (uintptr_t)oob, .mode = MTD_OPS_PLACE_OOB
    };
    int rc = ioctl(fd, MEMREAD, &r);
    *bits = r.ecc_stats.corrected_bitflips;
    *errors = r.ecc_stats.uncorrectable_errors;
    if (r.len != PAGE || r.ooblen != (oob ? 64 : 0)) return -1;
    if (rc < 0 && !(errno == EUCLEAN && *bits) && !(errno == EBADMSG && *errors))
        return -1;
    return 0;
}

static int scan(int fd, int slot, int pages, struct plan *p, uint8_t *copy)
{
    uint8_t buf[PAGE];
    unsigned logical = 0, left = 0;
    uint32_t sum = ~0u;
    memset(p, 0, sizeof *p);
    if (!geometry(fd)) return -1;
    for (unsigned i = 0; i < N; i++) {
        long long start = i * BLOCK;
        int bad = ioctl(fd, MEMGETBADBLOCK, &start);
        if (bad < 0) return -1;
        if (bad) { p->bad++; continue; }
        for (unsigned j = 0; j < BLOCK/PAGE; j++, logical += PAGE) {
            unsigned bits, errors, off = 0, pos = start + j*PAGE;
            if (read_page(fd, pos, buf, NULL, &bits, &errors)) return -1;
            if (copy) memcpy(copy + pos, buf, PAGE);
            if (!logical) {
                uint32_t hcrc = be32(buf+4);
                memset(buf+4, 0, 4);
                p->length = left = be32(buf+12);
                p->expected = be32(buf+24);
                p->header = be32(buf) == 0x27051956 && ~crc(~0u, buf, 64) == hcrc &&
                            left && left <= SLOT-64;
                off = 64;
            }
            p->bits += bits;
            p->errors += errors;
            if (pages && (bits || errors))
                printf("fw%d %s NAND=0x%08x partition=0x%08x logical=0x%08x region=%s corrected=%u failed=%u\n",
                       slot+1, paths[slot], 0x420000 + slot*SLOT + pos, pos, logical,
                       !p->header ? "unknown" : !logical ? "header+payload" :
                       !left ? "tail" : left < PAGE ? "payload+tail" : "payload", bits, errors);
            if (errors) p->failed[i] |= UINT64_C(1) << j;
            if (bits) p->all_corrected[i] |= UINT64_C(1) << j;
            if (p->header && left) {
                unsigned n = left < PAGE-off ? left : PAGE-off;
                if (bits) {
                    if (!p->corrected[i]) p->blocks++;
                    p->corrected[i] |= UINT64_C(1) << j;
                }
                p->image_bits += bits;
                p->image_errors += errors;
                sum = crc(sum, buf+off, n);
                left -= n;
            }
        }
    }
    p->actual = ~sum;
    p->valid = p->header && !left && p->actual == p->expected;
    return 0;
}

static int critical(const struct plan *p)
{
    if (!p->valid || p->image_errors) return 1;
    for (int i = 0; i < N; i++)
        if (p->corrected[i] && p->failed[i]) return 1;
    return 0;
}

static void report(int slot, const struct plan *p)
{
    printf("%s bad_blocks=%u corrected=%u failed=%u header=%s payload=%s "
           "image_corrected=%u image_failed=%u blocks=%u status=%s\n",
           paths[slot], p->bad, p->bits, p->errors, p->header ? "OK" : "INVALID",
           !p->header ? "unchecked" : p->valid ? "OK" : "BAD",
           p->image_bits, p->image_errors, p->blocks,
           critical(p) ? "CRITICAL" : p->blocks ? "WARNING" :
           p->bits || p->errors ? "TAIL" : "OK");
}

static int erased(const uint8_t *buf, unsigned n)
{
    while (n--) if (*buf++ != 0xff) return 0;
    return 1;
}

enum comparison { ECC_VARIATION = 1, UNSAFE_READ = 2 };

/* Re-read every page, including any unused suffix. Never discard unknown
 * spare-area metadata. Only bytes 40..63 are regenerated by Hamming ECC. */
/* Only pre-erase reads collect corrections instead of requiring
 * the same page mask. Data refresh and all readbacks remain strict. */
static int compare_block(int fd, unsigned start, const uint8_t *copy, uint64_t mask,
                         int marker, unsigned pass, uint64_t *observed)
{
    long long addr = start;
    int mismatch = 0;
    int bad = ioctl(fd, MEMGETBADBLOCK, &addr);
    if (bad != 0) {
        fprintf(stderr, "block=%u bad-block check rc=%d\n", start/BLOCK, bad);
        return -1;
    }
    for (unsigned j = 0; j < BLOCK/PAGE; j++) {
        unsigned bits, errors, pos = start + j*PAGE;
        uint8_t buf[PAGE], oob[64];
        if (read_page(fd, pos, buf, oob, &bits, &errors)) {
            fprintf(stderr, "block=%u page=%u offset=0x%08x MEMREAD failed or short\n",
                    start/BLOCK, j, pos);
            return -1;
        }
        if (!j && marker) {
            if (memcmp(oob+2, cleanmarker, sizeof cleanmarker)) {
                fprintf(stderr, "block=%u cleanmarker mismatch\n", start/BLOCK);
                return -1;
            }
            memset(oob+2, 255, sizeof cleanmarker);
        }
        int expected = !!(mask & (UINT64_C(1) << j));
        int different = !!memcmp(buf, copy+j*PAGE, PAGE);
        unsigned spare = 0;
        while (spare < 40 && oob[spare] == 0xff) spare++;
        if (observed && bits) *observed |= UINT64_C(1) << j;
        if (errors || different || (!observed && !!bits != expected) || spare < 40) {
            fprintf(stderr, "pass=%u block=%u page=%u offset=0x%08x "
                    "expected_ecc_present=%d corrected=%u failed=%u data_changed=%d",
                    pass, start/BLOCK, j, pos, expected, bits, errors, different);
            if (spare < 40) fprintf(stderr, " unexpected_oob_index=%u", spare);
            fputc('\n', stderr);
            if (!pass) return -1;
            mismatch |= errors || different || spare < 40 ? UNSAFE_READ : ECC_VARIATION;
        }
    }
    return mismatch;
}

static int verify_block(int fd, unsigned start, const uint8_t *copy, uint64_t mask,
                        int marker)
{
    return compare_block(fd, start, copy, mask, marker, 0, NULL);
}

/* Match the repair preflight's data-only scan followed by data + OOB.
 * Include blocks without corrections so newly affected pages are visible. */
static int verify_slot_reads(int fd, int slot)
{
    struct plan p;
    uint8_t *copy = malloc(SLOT);
    int rc = 2, unsafe = 0;
    if (!copy || scan(fd, slot, 0, &p, copy)) goto done;
    report(slot, &p);
    if (p.bad || p.errors || !p.valid) {
        fprintf(stderr, "Cannot compare: bad blocks, failed ECC or invalid firmware baseline.\n");
        if (!p.valid || p.image_errors)
            fprintf(stderr, "Do not boot FW%d. ECC refresh cannot restore this image. "
                    "Use a verified replacement image and a known recovery path.\n", slot+1);
        rc = 1;
        goto done;
    }
    rc = 0;
    for (unsigned pass = 1; pass <= 2; pass++) {
        unsigned changed = 0, ecc_only = 0;
        for (unsigned i = 0; i < N; i++) {
            int result = compare_block(fd, i*BLOCK, copy+i*BLOCK, p.all_corrected[i], 0, pass, NULL);
            if (result < 0) { rc = 2; goto done; }
            changed += result != 0;
            ecc_only += result == ECC_VARIATION;
            unsafe |= result & UNSAFE_READ;
        }
        printf("FW%d pass=%u mismatched_blocks=%u ecc_only=%u unsafe=%u\n",
               slot+1, pass, changed, ecc_only, changed - ecc_only);
        if (changed) rc = 1;
    }
    if (unsafe)
        puts("STOP: data changed, ECC failed or unexpected spare metadata was found. "
             "Do not refresh this slot. Check backups and recovery access.");
    else {
        puts("All three reads returned identical data. Firmware CRCs OK.");
        if (rc)
            puts("WARNING: only the pages needing ECC correction varied. "
                 "This is not a data mismatch. Repair checks all three reads again "
                 "and includes image blocks corrected on any read.");
        if (p.blocks || rc)
            printf("Optional manual refresh: axe-nand repair fw%d. "
                   "Verify external backup, recovery access and stable power first.\n", slot+1);
    }
done:
    if (rc == 2) fprintf(stderr, "Verification incomplete. Do not refresh until the read failure is resolved.\n");
    free(copy);
    return rc;
}

/* Check both the mount and the JFFS2 superblock. A read-only bind mount
 * alone would not stop garbage collection. Reject aliases and submounts. */
static int data_mount(void)
{
    FILE *f = fopen("/proc/self/mountinfo", "r");
    char line[4096], dev[32], path[512], flags[256], fs[32], src[128], opts[256];
    int state = -1;
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        char *sep = strstr(line, " - ");
        if (!sep || !strchr(line, '\n') ||
            sscanf(line, "%*s %*s %31s %*s %511s %255s", dev, path, flags) != 3 ||
            sscanf(sep+3, "%31s %127s %255s", fs, src, opts) != 3)
            goto invalid;
        if (!strncmp(path, "/mnt/data/", 10)) goto invalid;
        if (strcmp(path, "/mnt/data") && strcmp(fs, "jffs2")) continue;
        if (state != -1 || strcmp(path, "/mnt/data") || strcmp(fs, "jffs2") ||
            strcmp(dev, "31:4") || strcmp(src, "mtd:nand-data")) goto invalid;
        state = strncmp(flags, "ro", 2) == 0 && strncmp(opts, "ro", 2) == 0;
    }
    if (ferror(f)) goto invalid;
    fclose(f);
    return state;
invalid:
    fclose(f);
    return -1;
}

#define DATA_REFRESH "/sys/module/axe_flex_ro/parameters/refresh_data_v2"

static int driver_refresh(unsigned block, uint64_t mask, unsigned sum, int marker)
{
    char request[80];
    int len = snprintf(request, sizeof request, "%u %llx %08x %d\n",
                       block, (unsigned long long)mask, sum, marker);
    int ctl = open(DATA_REFRESH, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (ctl < 0) return -1;
    ssize_t n = write(ctl, request, len);
    return close(ctl) || n != len ? -1 : 0;
}

static int refresh_block(int fd, unsigned start, const uint8_t *copy, uint64_t mask,
                   int data, int marker)
{
    struct erase_info_user erase = { .start = start, .length = BLOCK };
    if (!mask || start % BLOCK || start >= (data ? DATA : SLOT) ||
        (marker && !data)) return -1;
    uint64_t observed = 0;
    if (compare_block(fd, start, copy, mask, marker, 0, &observed)) return -1;
    if (data) {
        if (data_mount() != 1 ||
            driver_refresh(start/BLOCK, mask, ~crc(~0u, copy, BLOCK), marker))
            return -1;
        return verify_block(fd, start, copy, 0, marker);
    }
    if (ioctl(fd, MEMERASE, &erase)) return -1;
    for (unsigned j = 0; j < BLOCK; j += PAGE)
        if (!erased(copy+j, PAGE) && pwrite(fd, copy+j, PAGE, start+j) != PAGE)
            return -1;
    return verify_block(fd, start, copy, 0, marker);
}

static int pause_watchdog(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return -1;
    if (!pause_deadline) pause_deadline = now.tv_sec + 300;
    if (now.tv_sec >= pause_deadline) {
        fprintf(stderr, "Five-minute maintenance window expired. No new erase. Verify before retrying.\n");
        return -1;
    }
    if (!runtime_active()) {
        resume_failed = 1;
        return -1;
    }
    int ctl = open(WDT_CTL, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (ctl < 0) { perror(WDT_CTL); return -1; }
    if (write(ctl, "PAUSE\n", 6) == 6 && wdt_flag(WDT_DIR "paused", 'Y') &&
        wdt_flag(WDT_DIR "armed", 'N'))
        return ctl;
    close(ctl);
    fprintf(stderr, "Watchdog pause not confirmed. No erase for this block.\n");
    return -1;
}

static int resume_watchdog(int ctl)
{
    int resumed = write(ctl, "RESUME", 6) == 6;
    if (close(ctl) || !resumed || !runtime_active()) {
        resume_failed = 1;
        return -1;
    }
    return 0;
}

static int refresh(int fd, unsigned start, const uint8_t *copy, uint64_t mask,
                   int data, int marker)
{
    if (!pause_requested)
        return refresh_block(fd, start, copy, mask, data, marker);
    int ctl = pause_watchdog();
    if (ctl < 0) return -1;
    int rc = refresh_block(fd, start, copy, mask, data, marker);
    return resume_watchdog(ctl) ? -1 : rc;
}

/* The driver resets pings to zero on every arm, including RESUME. */
static int confirm_feeder(void)
{
    puts("Watchdog rearmed. Waiting up to 20 seconds for a feeder ping.");
    fflush(stdout);
    for (int i = 0; i <= 20; i++) {
        unsigned pings;
        FILE *f = fopen(WDT_DIR "pings", "r");
        int ok = f && fscanf(f, "%u", &pings) == 1;
        if (f) fclose(f);
        if (!ok || !runtime_active()) return 0;
        if (pings) return 1;
        if (i < 20) sleep(1);
    }
    return 0;
}

static int test_watchdog(void)
{
    char answer[16];
    pause_requested = 1;
    if (nand_lock() < 0 || !repair_ready() || !isatty(0) || !isatty(1)) return 2;
    puts("Pause runtime watchdog for 17 seconds, resume and check feeder. No NAND access.");
    printf("Type PAUSE to continue: ");
    fflush(stdout);
    if (!fgets(answer, sizeof answer, stdin) || strcmp(answer, "PAUSE\n")) return 2;
    int ctl = pause_watchdog();
    if (ctl >= 0) {
        sleep(17);
        if (!resume_watchdog(ctl) && confirm_feeder()) {
            puts("PASS runtime watchdog rearmed and ping received. No NAND writes.");
            return 0;
        }
    }
    fprintf(stderr, "Watchdog test failed. Check hardware state immediately.\n");
    recovery_advice();
    return 2;
}

static int firmware_plan(int fd, int slot, struct plan *p, uint8_t *copy)
{
    if (scan(fd, slot, 0, p, copy)) {
        fprintf(stderr, "FW%d initial scan incomplete. No erase.\n", slot+1);
        return 2;
    }
    report(slot, p);
    if (!p->valid || p->errors || p->bad) {
        fprintf(stderr, "Invalid image, failed ECC or bad blocks. No erase.\n");
        return 1;
    }
    /* Byte equality with the CRC-checked baseline covers both uImage CRCs.
     * With no bad blocks, physical and logical offsets are identical. */
    unsigned pages = (64 + p->length + PAGE-1) / PAGE;
    for (unsigned pass = 2; pass <= 3; pass++) {
        for (unsigned i = 0; i < N; i++) {
            uint64_t observed = 0;
            if (compare_block(fd, i*BLOCK, copy+i*BLOCK, p->corrected[i],
                              0, pass, &observed)) {
                fprintf(stderr, "Firmware comparison failed. No erase.\n");
                return 2;
            }
            unsigned first = i * (BLOCK/PAGE);
            if (first >= pages) continue;
            if (pages-first < BLOCK/PAGE)
                observed &= (UINT64_C(1) << (pages-first)) - 1;
            if (observed && !p->corrected[i]) p->blocks++;
            p->corrected[i] |= observed;
        }
        printf("FW%d read %u/3 identical, cumulative image blocks=%u\n",
               slot+1, pass, p->blocks);
    }
    return 0;
}

/* Request a dated recheck before the first write or the data RO remount. */
static int request_recheck(int mounted)
{
    if (mounted != 0) {
        fprintf(stderr, "Cannot persist recheck request; run axe-nand-health --refresh after reboot.\n");
        return 0;
    }
    const char *path = "/mnt/data/.axe-nand-recheck";
    struct stat st;
    if (mkdir(path, 0700) && (errno != EEXIST || lstat(path, &st) || !S_ISDIR(st.st_mode))) {
        perror("Cannot request NAND recheck; no erase");
        return -1;
    }
    return 0;
}

static int final_check(int slot, const struct plan *before, const struct plan *after)
{
    report(slot, after);
    if (critical(after) || after->errors || after->length != before->length ||
        after->expected != before->expected || after->bad != before->bad) {
        fprintf(stderr, "FW%d final verification failed: length %u->%u, expected CRC %08x->%08x, "
                "computed CRC %08x, bad blocks %u->%u, failed ECC %u.\n",
                slot+1, before->length, after->length, before->expected, after->expected,
                after->actual, before->bad, after->bad, after->errors);
        return 2;
    }
    if (after->blocks) {
        fprintf(stderr, "FW%d CRCs OK, but the final scan needed ECC correction in %u image block(s). "
                "A clean read was not confirmed. No automatic retry.\n", slot+1, after->blocks);
        for (unsigned i = 0; i < N; i++)
            if (after->corrected[i])
                fprintf(stderr, "FW%d block %u: %s.\n", slot+1, i,
                        before->corrected[i] ? "already refreshed" : "not in original repair plan");
        return 2;
    }
    return 0;
}

static int repair(int slot)
{
    const char *dev = slot ? "/dev/mtd3" : "/dev/mtd2";
    struct plan p, after;
    char answer[32], name[32];
    int fd = open(paths[slot], O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    uint8_t *copy = malloc(SLOT);
    if (fd < 0) { perror(paths[slot]); return 2; }
    if (!copy) { perror("Firmware buffer"); return 2; }
    int rc = firmware_plan(fd, slot, &p, copy);
    if (rc) return rc;
    if (!p.blocks) { puts("No firmware blocks need refreshing."); return 0; }
    for (unsigned i = 0; i < N; i++) {
        if (!p.corrected[i]) continue;
        printf("FW%d block %u offset 0x%08x\n", slot+1, i, i*BLOCK);
    }
    close(fd);
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "Firmware repair requires an interactive terminal. No erase.\n");
        return 2;
    }
    printf("WARNING: Power loss may make FW%d unbootable. Do not disconnect power.\n"
           "Refresh %u x 128 KiB? Type REPAIR to continue: ", slot+1, p.blocks);
    fflush(stdout);
    if (!fgets(answer, sizeof answer, stdin) || strcmp(answer, "REPAIR\n")) {
        fprintf(stderr, "Cancelled. No firmware writes.\n");
        return 2;
    }

    FILE *f = fopen(slot ? "/sys/class/mtd/mtd3/name" : "/sys/class/mtd/mtd2/name", "r");
    if (!f || !fgets(name, sizeof name, f) || strcmp(name, slot ? "nand-fw2\n" : "nand-fw1\n")) {
        fprintf(stderr, "Cannot confirm FW%d partition name. No erase.\n", slot+1);
        return 2;
    }
    fclose(f);
    fd = open(dev, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) || !S_ISCHR(st.st_mode) ||
        major(st.st_rdev) != 90 || minor(st.st_rdev) != (unsigned)(4 + slot*2) ||
        !geometry(fd)) {
        fprintf(stderr, "Cannot confirm writable FW%d device and geometry. No erase.\n", slot+1);
        return 2;
    }
    sigset_t set;
    sigfillset(&set);
    if (sigprocmask(SIG_BLOCK, &set, NULL) || !repair_ready() ||
        request_recheck(data_mount()) || mark_scan_stale()) {
        fprintf(stderr, "FW%d maintenance setup failed. No erase.\n", slot+1);
        return 2;
    }
    printf("FW%d: refreshing %u blocks with readback%s. Do not disconnect power.\n",
           slot+1, p.blocks, pause_requested ? "; watchdog pauses and resumes per block" : "");
    fflush(stdout);
    sync();
    for (unsigned i = 0; i < N; i++) {
        if (!p.corrected[i]) continue;
        syslog(LOG_WARNING, "FW%d refreshing block %u", slot+1, i);
        if (refresh(fd, i*BLOCK, copy+i*BLOCK, p.corrected[i], 0, 0)) {
            syslog(LOG_ERR, "FW%d block %u refresh failed; verify before reboot", slot+1, i);
            fprintf(stderr, "Block %u failed. Do not reboot; check firmware.\n", i);
            return 2;
        }
    }
    printf("FW%d: all %u planned blocks passed readback. Checking the full slot.\n", slot+1, p.blocks);
    fflush(stdout);
    if (scan(fd, slot, 0, &after, NULL)) {
        fprintf(stderr, "FW%d final scan incomplete: could not read the full slot.\n", slot+1);
        return 2;
    }
    if (final_check(slot, &p, &after)) return 2;
    syslog(LOG_NOTICE, "FW%d refreshed and verified", slot+1);
    puts("Firmware verified.");
    return 0;
}

struct data_block {
    uint8_t *copy;
    uint64_t mask;
    int marker;
};

static void data_advice(void)
{
    puts("Optional ECC refresh: axe-nand repair data\n"
         "Verify an external backup, recovery access and stable power. Stop users of /mnt/data.\n"
         "After confirmation, repair remounts /mnt/data read-only and checks three reads before writing.\n"
         "No manual remount needed. Reboot required after maintenance.");
}

static int scan_data(int fd, int pages, struct data_block *plan)
{
    struct mtd_info_user m;
    unsigned bad = 0, corrected = 0, failed = 0, blocks = 0;
    static uint8_t buf[BLOCK];
    if (fd < 0 || ioctl(fd, MEMGETINFO, &m) || m.type != MTD_NANDFLASH ||
        m.writesize != PAGE || m.erasesize != BLOCK || m.oobsize != 64 ||
        (m.size != DATA && (plan || m.size != 0x3be0000))) return 2;
    /* Exclude four reserved BBT blocks even on a full-size RO partition. */
    for (long long pos = 0; pos < DATA; pos += BLOCK) {
        int skip = ioctl(fd, MEMGETBADBLOCK, &pos);
        if (skip < 0) return 2;
        if (skip) { bad++; continue; }
        int affected = 0;
        uint8_t oob[64];
        uint64_t mask = 0;
        for (unsigned j = 0; j < BLOCK; j += PAGE) {
            unsigned bits, errors;
            if (read_page(fd, pos+j, buf+j, plan ? oob : NULL, &bits, &errors)) return 2;
            if (plan) {
                if (!j && !memcmp(oob+2, cleanmarker, sizeof cleanmarker)) {
                    plan[pos/BLOCK].marker = 1;
                    memset(oob+2, 255, sizeof cleanmarker);
                }
                if (!erased(oob, 40)) {
                    fprintf(stderr, "Unexpected OOB at data offset 0x%08llx\n", pos+j);
                    return 2;
                }
            }
            if (bits) mask |= UINT64_C(1) << (j/PAGE);
            if (bits || errors) {
                affected = 1;
                if (pages)
                    printf("data /dev/mtd4ro partition=0x%08llx corrected=%u failed=%u\n",
                           pos+j, bits, errors);
            }
            corrected += bits;
            failed += errors;
        }
        blocks += affected;
        if (plan) {
            struct data_block *b = &plan[pos/BLOCK];
            b->copy = malloc(BLOCK);
            if (!b->copy) return 2;
            memcpy(b->copy, buf, BLOCK);
            b->mask = mask;
        }
    }
    if (pages) printf("data ");
    printf("/dev/mtd4ro bad_blocks=%u corrected=%u failed=%u blocks=%u status=%s\n",
           bad, corrected, failed, blocks, failed ? "CRITICAL" : corrected ? "WARNING" : "OK");
    if (pages && failed) puts("Uncorrectable data errors. Back up /mnt/data. Do not refresh.");
    else if (pages && corrected && !plan) data_advice();
    return failed ? 1 : 0;
}

/* Retain every good block until the last pass: even a clean first read
 * can be followed by a correctable error. Bad blocks must stay bad. */
static int data_plan(int fd, struct data_block *plan)
{
    if (data_mount() != 1) return 2;
    int rc = scan_data(fd, 1, plan);
    if (rc) return rc;
    for (unsigned pass = 2; pass <= 3; pass++) {
        unsigned blocks = 0;
        if (data_mount() != 1) return 2;
        for (unsigned i = 0; i < DATA_BLOCKS; i++) {
            struct data_block *b = &plan[i];
            long long addr = i*BLOCK;
            if (!b->copy) {
                if (ioctl(fd, MEMGETBADBLOCK, &addr) <= 0) return 2;
                continue;
            }
            if (compare_block(fd, i*BLOCK, b->copy, b->mask, b->marker, pass, &b->mask))
                return 2;
            blocks += !!b->mask;
        }
        printf("data read %u/3 identical, cumulative blocks=%u\n", pass, blocks);
    }
    if (data_mount() != 1) return 2;
    for (unsigned i = 0; i < DATA_BLOCKS; i++) {
        if (plan[i].mask)
            printf("data block %u offset 0x%08x\n", i, i*BLOCK);
        else {
            free(plan[i].copy);
            plan[i].copy = NULL;
        }
    }
    return 0;
}

static int repair_data(void)
{
    static struct data_block plan[DATA_BLOCKS];
    char name[32], answer[32];
    struct stat st;
    int mounted = data_mount();
    if (access(DATA_REFRESH, W_OK)) {
        fprintf(stderr, "Guarded FLEX refresh unavailable. No erase.\n");
        return 2;
    }
    if (mounted < 0 || !isatty(0) || !isatty(1) || geteuid() ||
        !access("/mnt/axe-control/axe.safe", F_OK) ||
        !access("/mnt/axe-control/axe.data-ro", F_OK)) return 2;
    FILE *f = fopen("/sys/class/mtd/mtd4/name", "r");
    if (!f || !fgets(name, sizeof name, f) || strcmp(name, "nand-data\n")) return 2;
    fclose(f);
    int fd = open("/dev/mtd4ro", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    struct mtd_info_user m;
    if (fd < 0 || fstat(fd, &st) || !S_ISCHR(st.st_mode) ||
        major(st.st_rdev) != 90 || minor(st.st_rdev) != 9 ||
        ioctl(fd, MEMGETINFO, &m) || m.size != DATA || !(m.flags & MTD_WRITEABLE))
        return 2;
    puts("WARNING: Verify an external backup first. Stop users of /mnt/data.\n"
         "Power loss during erase/write can destroy data. Keep power connected.\n"
         "/mnt/data will stay mounted read-only. Reboot required afterwards.\n"
         "Refresh ECC-correctable blocks only; JFFS2 CRC errors are not repaired.");
    printf("Type REPAIR to continue: ");
    fflush(stdout);
    if (!fgets(answer, sizeof answer, stdin) || strcmp(answer, "REPAIR\n")) return 2;
    sigset_t set;
    sigfillset(&set);
    if (sigprocmask(SIG_BLOCK, &set, NULL) || request_recheck(mounted)) return 2;
    sync();
    if (!mounted && mount(NULL, "/mnt/data", NULL,
                          MS_REMOUNT | MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL)) {
        perror("Cannot remount /mnt/data read-only; no erase");
        return 2;
    }
    if (data_mount() != 1) {
        fprintf(stderr, "Cannot verify read-only JFFS2. No erase. Check mount before reboot.\n");
        return 2;
    }
    puts("/mnt/data is read-only. Do not remount. Reboot after completion.");
    if (!repair_ready() || mark_scan_stale()) return 2;
    int flag = open("/var/run/axe-nand-reboot", O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (flag < 0) {
        perror("Cannot set reboot flag; no erase");
        return 2;
    }
    close(flag);
    if (data_plan(fd, plan)) {
        fprintf(stderr, "Three-read data check failed. No erase.\n");
        return 2;
    }
    for (unsigned i = 0; i < DATA_BLOCKS; i++) {
        struct data_block *b = &plan[i];
        if (!b->copy) continue;
        syslog(LOG_WARNING, "nand-data refreshing block %u", i);
        if (refresh(fd, i*BLOCK, b->copy, b->mask, 1, b->marker)) {
            syslog(LOG_ERR, "nand-data refresh failed block %u", i);
            fprintf(stderr, "Block %u failed. Keep read-only; check backup and recovery access before reboot.\n", i);
            return 2;
        }
    }
    close(fd);
    syslog(LOG_NOTICE, "nand-data refresh complete; reboot required");
    puts("ECC refresh complete. /mnt/data remains read-only.");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1 || (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")))) {
        puts("Usage: axe-nand COMMAND\n"
             "  check [--ram-only]      Save health report if synchronized and writable unless --ram-only\n"
             "  pages [fw1|fw2|data]    Read page details for all partitions or just one\n"
             "  verify fw1|fw2|data     Read only; data requires a read-only mount\n"
             "  preflight               Check maintenance prerequisites without scanning or writing\n"
             "  test-watchdog           Confirm pause and resume without writing NAND (interactive)\n"
             "  repair fw1|fw2|data [--pause-watchdog]   Experimental ECC refresh after confirmation\n"
             "Data repair automatically remounts /mnt/data read-only until reboot.\n"
             "The option pauses only the AXE runtime watchdog per block and restores it automatically.\n"
             "Verify external backups, recovery access and stable power first.\n"
             "Use axe-status and axe-nand preflight. Never kill the watchdog feeder.");
        return argc == 1 ? 2 : 0;
    }
    if (argc == 2 && !strcmp(argv[1], "test-watchdog")) return test_watchdog();
    if (argc == 2 && !strcmp(argv[1], "preflight")) {
        if (!repair_ready()) return 2;
        puts("FLEX and watchdog checks passed; no pending reboot. "
             "No lock taken. Image and backup not checked. No NAND writes.");
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "probe")) {
        int fd = open("/axe_flex_ro.ko", O_RDONLY);
        if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) {
            perror("axe_flex_ro");
            return 1;
        }
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "verify") && !strcmp(argv[2], "data")) {
        static struct data_block plan[DATA_BLOCKS];
        if (nand_lock() < 0) return 2;
        int mounted = data_mount();
        if (mounted != 1) {
            if (mounted < 0)
                fprintf(stderr, "Cannot identify a unique NAND data mount. Check axe-status. No changes.\n");
            else {
                puts("Verification needs a read-only filesystem for three stable reads. No changes made.\n"
                     "Inspect without remounting: axe-nand pages data");
                data_advice();
            }
            return 2;
        }
        int fd = open("/dev/mtd4ro", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) { perror("/dev/mtd4ro"); return 2; }
        int rc = data_plan(fd, plan);
        if (!rc) {
            for (unsigned i = 0; i < DATA_BLOCKS; i++)
                if (plan[i].mask) { data_advice(); return 0; }
            puts("No data blocks need refreshing.");
        } else if (rc == 2) puts("Data verification incomplete. Do not refresh.");
        return rc;
    }
    if (argc == 3 && !strcmp(argv[1], "verify") &&
        (!strcmp(argv[2], "fw1") || !strcmp(argv[2], "fw2"))) {
        int slot = !strcmp(argv[2], "fw2");
        if (nand_lock() < 0) return 2;
        int fd = open(paths[slot], O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) { perror(paths[slot]); return 2; }
        return verify_slot_reads(fd, slot);
    }
    int fixing = (argc == 3 || (argc == 4 && !strcmp(argv[3], "--pause-watchdog"))) &&
                 !strcmp(argv[1], "repair") &&
                 (!strcmp(argv[2], "fw1") || !strcmp(argv[2], "fw2") ||
                  !strcmp(argv[2], "data"));
    if (!strcmp(argv[1], "check") &&
        (argc == 2 || (argc == 3 && !strcmp(argv[2], "--ram-only")))) {
        execl("/bin/axe-nand-health", "axe-nand-health", argc == 3 ? "--ram-only" : "--check", (char *)NULL);
        perror("Cannot start NAND health check");
        return 2;
    }
    int pages = (argc == 2 || argc == 3) && !strcmp(argv[1], "pages");
    int selected = -1;
    if (pages && argc == 3) {
        if (!strcmp(argv[2], "fw1")) selected = 0;
        else if (!strcmp(argv[2], "fw2")) selected = 1;
        else if (!strcmp(argv[2], "data")) selected = 2;
        else { fprintf(stderr, "Usage: axe-nand pages [fw1|fw2|data]\n"); return 2; }
    }
    if (fixing || pages || (argc == 2 && !strcmp(argv[1], "check-raw"))) {
        int lock = nand_lock();
        if (lock < 0) return 2;
        if (fixing) {
            target = argv[2];
            pause_requested = argc == 4;
            if (!repair_ready()) return 2;
            if (pause_requested)
                puts("REPAIR also authorizes pausing the runtime watchdog for each block, including readback.\n"
                     "A hang during a pause may need manual recovery. No configuration changes.");
            openlog("axe-nand", LOG_PID, LOG_DAEMON);
            int data = !strcmp(target, "data");
            int rc = data ? repair_data() : repair(!strcmp(target, "fw2"));
            if (pause_requested) {
                if (resume_failed || !runtime_active()) {
                    fprintf(stderr, "WARNING: Watchdog restoration not confirmed. No further writes.\n");
                    recovery_advice();
                    return 2;
                }
                if (pause_deadline) {
                    if (!confirm_feeder()) {
                        fprintf(stderr, "WARNING: Watchdog feeder ping not confirmed. Reset possible.\n");
                        recovery_advice();
                        return 2;
                    }
                    puts("Runtime watchdog active again. Feeder ping confirmed. No action needed for the watchdog.");
                } else {
                    puts("Runtime watchdog remained active; no pause needed.");
                }
            }
            if (data) {
                if (rc) fprintf(stderr, "Data repair refused, cancelled or incomplete.\n");
                else puts("Reboot now: reboot");
                return rc;
            }
            if (rc) {
                if (!absent("/var/run/axe-nand-stale"))
                    fprintf(stderr, "Do not reboot yet. Check the slot: axe-nand verify %s. "
                            "Update the login report: axe-nand check.\n", target);
                return rc;
            }
            close(lock);
            sigset_t empty;
            sigemptyset(&empty);
            if (sigprocmask(SIG_SETMASK, &empty, NULL)) return 2;
            execl("/bin/axe-nand-health", "axe-nand-health", "--refresh", (char *)NULL);
            perror("Cannot update health report");
            return 2;
        }
        if (!pages) {
            /* Report activity only after obtaining the NAND lock. Released on exit. */
            int scan = open("/var/run/axe-health/scan.lock",
                            O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
            if (scan < 0 || flock(scan, LOCK_EX | LOCK_NB)) {
                perror("NAND scan lock");
                return 2;
            }
        }
        int rc = 0;
        for (int i = 0; i < 2; i++) {
            if (selected >= 0 && selected != i) continue;
            struct plan p;
            int fd = open(paths[i], O_RDONLY | O_NOFOLLOW);
            if (fd < 0 || scan(fd, i, pages, &p, NULL)) {
                fprintf(stderr, "Incomplete scan: %s\n", paths[i]);
                return 2;
            }
            close(fd);
            if (pages) printf("fw%d ", i+1);
            report(i, &p);
            if (pages && (p.blocks || p.errors || !p.valid)) {
                printf("Verify: axe-nand verify fw%d\n", i+1);
                if (critical(&p)) puts("Do not boot this slot until verified. Replacement may be required.");
                else if (!p.bad && !p.errors && p.blocks)
                    printf("After verification and backup: axe-nand repair fw%d\n", i+1);
            }
            if (!p.valid || p.errors) rc = 1;
        }
        if (selected == 0 || selected == 1) return rc;
        int fd = open("/dev/mtd4ro", O_RDONLY | O_NOFOLLOW);
        int data = scan_data(fd, pages, NULL);
        if (fd >= 0) close(fd);
        if (data == 2 || fflush(stdout) || ferror(stdout)) {
            fprintf(stderr, "Incomplete NAND scan or output error. Report not updated.\n");
            return 2;
        }
        return rc | data;
    }
    if (argc == 2 && !strcmp(argv[1], "mount")) {
        if (!mount("mtd:nand-data", "/mnt/data", "jffs2",
                   MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC, NULL))
            return 0;
        perror("nand-data");
        return 1;
    }
    fprintf(stderr, "usage: axe-nand probe|check|pages|mount|verify fw1|fw2|data|repair fw1|fw2|data\n");
    return 2;
}
