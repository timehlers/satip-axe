// SPDX-License-Identifier: GPL-2.0-only
/* Host only: no access to real MTD devices. */
#define _GNU_SOURCE
#include <assert.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <syslog.h>
#include <errno.h>
#include <string.h>
enum scenario { OK, ALREADY_RO, CANCEL, WATCHDOG, WRONG_DEVICE, BUSY, STILL_RW,
                NO_FLAG, UNCORRECTABLE, ERASE_ERROR, BAD_READBACK, INTERMITTENT,
                CHANGED, LOST_MARKER, BAD_OOB, READBACK_ECC, OLD_DRIVER };
static enum scenario test;
static int live_wdt, paused, pause_error, resume_error, pauses, resumes;
static unsigned ping_count, waited;
static unsigned fake_sleep(unsigned seconds) { waited += seconds; return 0; }
#define sleep fake_sleep
static int locked, stale, reboot_flag, remounts, synced, cli, requests, pending;
static int fake_mkdir(const char *path, mode_t mode)
{
    assert(locked && !synced && mode == 0700 && !strcmp(path, "/mnt/data/.axe-nand-recheck"));
    pending++;
    return 0;
}
#define mkdir fake_mkdir
static int fake_access(const char *, int);
static int fake_stat(int, struct stat *);
static int fake_mount(const char *, const char *, const char *, unsigned long, const void *);
static int fake_lock(int fd, int op)
{
    assert(fd == 102 && op == (LOCK_EX | LOCK_NB));
    locked = 1;
    return 0;
}
#define flock fake_lock
#define access fake_access
#define fstat fake_stat
#define mount fake_mount
#define sync() (synced = 1)
#define isatty(fd) 1
#define geteuid() 0
#define openlog(...) ((void)0)
#define syslog(...) ((void)0)
static int fake_open(const char *, int, ...);
static int fake_close(int);
static ssize_t fake_request(int, const void *, size_t);
#define open fake_open
#define close fake_close
#define write fake_request
static FILE *mount_info(const char *, const char *);
#define fopen mount_info
static int fake_ioctl(int fd, unsigned long op, void *arg);
static ssize_t fake_write(int fd, const void *buf, size_t n, off_t pos);
#define ioctl fake_ioctl
#define pwrite fake_write
#define main unused_main
#include "../tools/target/axe-nand.c"
#undef main
#undef fopen

static uint8_t flash[DATA], copy[SLOT];
static unsigned corrected, failed, erases, metadata, short_write, marker, data, rw;
static int erase_fail, corrupt, verify_mode;
static unsigned reads;

static int fake_open(const char *path, int flags, ...)
{
    if (!strcmp(path, "/var/run/axe-nand.lock")) return 102;
    if (!strcmp(path, WDT_CTL)) return 105;
    if (!strcmp(path, "/dev/mtd4ro")) {
        assert(locked && (flags & O_ACCMODE) == O_RDONLY && (flags & O_NOFOLLOW));
        return 100;
    }
    if (!strcmp(path, "/var/run/axe-nand-stale")) {
        assert(locked && !rw);
        stale = 1;
        return 103;
    }
    if (!strcmp(path, "/var/run/axe-nand-reboot")) {
        assert(stale && (flags & O_EXCL) && !reboot_flag);
        if (test == NO_FLAG) { errno = EACCES; return -1; }
        reboot_flag = 1;
        return 104;
    }
    assert(!strcmp(path, DATA_REFRESH));
    assert(flags & O_WRONLY);
    return 101;
}

static int fake_close(int fd) { assert(fd >= 100 && fd <= 105); return 0; }

static int fake_access(const char *path, int mode)
{
    if (live_wdt && (!strcmp(path, WDT_CTL) || !strcmp(path, "/sys/module/axe_wdt_reset"))) return 0;
    if (mode == W_OK) {
        assert(!strcmp(path, DATA_REFRESH));
        if (test == OLD_DRIVER) return -1;
        return 0;
    }
    if (test == WATCHDOG && !strcmp(path, "/dev/watchdog")) return 0;
    if (reboot_flag && !strcmp(path, "/var/run/axe-nand-reboot")) return 0;
    errno = ENOENT;
    return -1;
}

static int fake_stat(int fd, struct stat *st)
{
    assert(fd == 100);
    st->st_mode = S_IFCHR;
    st->st_rdev = makedev(90, test == WRONG_DEVICE ? 7 : 9);
    return 0;
}

static int fake_mount(const char *src, const char *path, const char *fs,
                      unsigned long flags, const void *opts)
{
    assert(!src && !fs && !opts && !strcmp(path, "/mnt/data"));
    assert(flags == (MS_REMOUNT | MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC));
    assert(synced && locked && rw && !stale);
    remounts++;
    if (test == BUSY) { errno = EBUSY; return -1; }
    rw = test == STILL_RW;
    return 0;
}

static ssize_t fake_request(int fd, const void *buf, size_t n)
{
    if (fd == 105) {
        assert(live_wdt && n == 6);
        if (!memcmp(buf, "PAUSE\n", n)) {
            assert(!paused);
            pauses++;
            if (pause_error) return -1;
            paused = 1;
        } else {
            assert(!memcmp(buf, "RESUME", n));
            resumes++;
            if (resume_error) return -1;
            paused = 0;
        }
        return n;
    }
    unsigned block, sum, mark;
    unsigned long long mask;
    assert(fd == 101 && !rw && data);
    assert(!cli || (locked && synced && stale && reboot_flag));
    requests++;
    assert(sscanf(buf, "%u %llx %x %u", &block, &mask, &sum, &mark) == 4);
    assert(block == 1 && mask == 2 && mark == marker);
    assert(sum == ~crc(~0u, flash+BLOCK, BLOCK));
    if (erase_fail) return -1;
    corrected = test == READBACK_ECC ? BLOCK+PAGE : 0;
    erases++;
    if (corrupt) flash[BLOCK] ^= 1;
    return n;
}

static FILE *mount_info(const char *path, const char *mode)
{
    assert(!strcmp(mode, "r"));
    FILE *f = tmpfile();
    assert(f);
    if (!strcmp(path, "/sys/module/axe_flex_ro/parameters/data_stats"))
        fputs("erases=0 markers=0 errors=0\n", f);
    else if (!strcmp(path, "/tmp/axe-runtime-wdt")) {
        if (live_wdt) fprintf(f, "active pid=%d interval=15 timeout=86\n", getpid());
        else fputs("off\n", f);
    }
    else if (!strcmp(path, WDT_DIR "runtime")) fputs("Y\n", f);
    else if (!strcmp(path, WDT_DIR "pings")) fprintf(f, "%u\n", ping_count);
    else if (!strcmp(path, WDT_DIR "armed")) fputs(paused ? "N\n" : "Y\n", f);
    else if (!strcmp(path, WDT_DIR "paused")) fputs(paused ? "Y\n" : "N\n", f);
    else if (!strcmp(path, "/sys/class/mtd/mtd4/name")) fputs("nand-data\n", f);
    else {
        assert(!strcmp(path, "/proc/self/mountinfo"));
        fprintf(f, "30 1 31:4 / /mnt/data %s,nosuid - jffs2 mtd:nand-data %s\n",
                cli && rw ? "rw" : "ro", rw ? "rw" : "ro");
    }
    rewind(f);
    return f;
}

static int fake_ioctl(int fd, unsigned long op, void *arg)
{
    assert(fd == 100);
    if (op == MEMGETINFO) {
        *(struct mtd_info_user *)arg = (struct mtd_info_user){
            .type=MTD_NANDFLASH, .flags=MTD_WRITEABLE, .size=data ? DATA : SLOT, .erasesize=BLOCK, .writesize=PAGE, .oobsize=64 };
        return 0;
    }
    if (op == MEMGETBADBLOCK) return !verify_mode && *(long long *)arg == 0;
    if (op == MEMERASE) {
        struct erase_info_user *e = arg;
        assert(!data && e->start == BLOCK && e->length == BLOCK);
        if (erase_fail) return -1;
        memset(flash+BLOCK, 0xff, BLOCK);
        erases++;
        marker = 0;
        corrected = 0;
        return 0;
    }
    assert(op == MEMREAD);
    struct mtd_read_req *r = arg;
    assert(r->len == PAGE && r->start+PAGE <= (data ? DATA : SLOT));
    memcpy((void *)(uintptr_t)r->usr_data, flash+r->start, PAGE);
    if (verify_mode >= 3) {
        if (!r->start) reads++;
        if (verify_mode == 4 && reads == 3 && r->start == BLOCK)
            *(uint8_t *)(uintptr_t)r->usr_data ^= 1;
        if ((reads == 2 && r->start == BLOCK-PAGE) ||
            (reads == 3 && r->start == BLOCK) ||
            (reads == 3 && r->start == BLOCK+PAGE))
            r->ecc_stats.corrected_bitflips = 1;
    }
    if (r->usr_oob) memset((void *)(uintptr_t)r->usr_oob, metadata ? 0 : 255, 64);
    if (r->usr_oob && marker && r->start == BLOCK)
        memcpy((uint8_t *)(uintptr_t)r->usr_oob+2, cleanmarker, 8);
    if (cli && r->start == BLOCK) {
        reads++;
        if (test == INTERMITTENT) corrected = reads == 3 ? BLOCK+PAGE : 0;
        if (test == LOST_MARKER && reads == 2)
            memset((void *)(uintptr_t)r->usr_oob, 255, 64);
    }
    if (cli && reads == 3 && r->start == DATA-PAGE) {
        if (test == CHANGED) *(uint8_t *)(uintptr_t)r->usr_data ^= 1;
        if (test == BAD_OOB) *(uint8_t *)(uintptr_t)r->usr_oob = 0;
    }
    if (r->start == failed) {
        r->ecc_stats.uncorrectable_errors = 1;
        errno = EBADMSG;
        return -1;
    }
    if (r->start == corrected) {
        if (verify_mode == 2 && r->usr_oob) return 0;
        r->ecc_stats.corrected_bitflips = 1;
        errno = EUCLEAN;
        return -1;
    }
    return 0;
}

static ssize_t fake_write(int fd, const void *buf, size_t n, off_t pos)
{
    assert(fd == 100 && (pos == BLOCK || pos == BLOCK+PAGE) && n == PAGE);
    if (short_write) return PAGE/2;
    memcpy(flash+pos, buf, n);
    return n;
}

static void put(uint8_t *p, uint32_t v)
{
    v = htonl(v);
    memcpy(p, &v, 4);
}

/* Each command owns its signal mask and static plan until process exit. */
static void command(enum scenario which)
{
    fflush(NULL);
    pid_t child = fork();
    assert(child >= 0);
    if (child) {
        int status;
        assert(waitpid(child, &status, 0) == child);
        assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
        return;
    }
    cli = data = marker = 1;
    test = which;
    rw = test != ALREADY_RO;
    corrected = BLOCK + PAGE;
    failed = test == UNCORRECTABLE ? DATA - PAGE : 0;
    erase_fail = test == ERASE_ERROR;
    corrupt = test == BAD_READBACK;
    requests = erases = reads = 0;
    FILE *input = tmpfile(), *output = tmpfile();
    assert(input && output);
    fputs(test == CANCEL ? "no\n" : "REPAIR\n", input);
    rewind(input);
    assert(dup2(fileno(input), 0) == 0 && dup2(fileno(output), 1) == 1);
    assert(dup2(fileno(output), 2) == 2);
    char *args[] = {"axe-nand", "repair", "data", NULL};
    int rc = unused_main(3, args);
    fflush(NULL);
    rewind(output);
    char log[4096] = {0};
    assert(fread(log, 1, sizeof log - 1, output));
    int success = test == OK || test == ALREADY_RO || test == INTERMITTENT;
    assert(rc == (success ? 0 : 2));
    assert(!!strstr(log, "Type REPAIR") == (test != WATCHDOG && test != WRONG_DEVICE && test != OLD_DRIVER));
    assert(!!strstr(log, "Reboot now: reboot") == success);
    int write_attempt = success || test == ERASE_ERROR || test == BAD_READBACK || test == READBACK_ECC;
    int scan_attempt = write_attempt || test == UNCORRECTABLE || test == CHANGED ||
                       test == LOST_MARKER || test == BAD_OOB;
    assert(remounts == (test != ALREADY_RO && test != CANCEL &&
                        test != WATCHDOG && test != WRONG_DEVICE && test != OLD_DRIVER));
    assert(stale == (scan_attempt || test == NO_FLAG));
    assert(pending == remounts);
    assert(reboot_flag == scan_attempt);
    assert(requests == write_attempt);
    assert(!!strstr(log, "Block 1 failed") == (write_attempt && !success));
    assert(erases == (success || test == BAD_READBACK || test == READBACK_ECC));
    assert(!reboot_flag || (!rw && !maintenance_ready()));
    _exit(0);
}

int main(void)
{
    struct plan p;
    uint8_t *h = flash+BLOCK;
    memset(flash, 255, SLOT);
    memset(h, 0, 64+PAGE);
    put(h, 0x27051956);
    put(h+12, PAGE);
    put(h+24, ~crc(~0u, h+64, PAGE));
    put(h+4, ~crc(~0u, h, 64));
    memcpy(flash, h, BLOCK);
    verify_mode = 1;
    failed = SLOT;
    corrected = SLOT-PAGE;
    assert(!verify_slot_reads(100, 1));
    verify_mode = 2;
    corrected = PAGE;
    assert(verify_slot_reads(100, 1) == 1 && !erases && !requests);
    memset(flash+4, 0, 4);
    put(flash+12, BLOCK);
    put(flash+24, ~crc(~0u, flash+64, BLOCK));
    put(flash+4, ~crc(~0u, flash, 64));
    verify_mode = 3;
    assert(!firmware_plan(100, 1, &p, copy) && reads == 3);
    struct plan after = p;
    assert(final_check(1, &p, &after) == 2);
    after.blocks = after.bits = after.image_bits = 0;
    memset(after.corrected, 0, sizeof after.corrected);
    assert(!final_check(1, &p, &after));
    after.expected++;
    assert(final_check(1, &p, &after) == 2);
    after.expected--;
    after.valid = 0;
    assert(final_check(1, &p, &after) == 2);
    assert(p.blocks == 2 && p.corrected[0] == (UINT64_C(1)<<63 | 2));
    assert(p.corrected[1] == 1);
    verify_mode = 4;
    reads = 0;
    assert(verify_slot_reads(100, 1) == 1 && reads == 3 && !erases);
    reads = 0;
    assert(firmware_plan(100, 1, &p, copy) == 2 && reads == 3 && !erases);
    failed = SLOT-PAGE;
    assert(firmware_plan(100, 1, &p, copy) == 1 && !erases);
    verify_mode = failed = 0;
    corrected = 2*BLOCK;
    assert(!scan(100, 0, 0, &p, copy) && !critical(&p) && !p.blocks && p.bits==1);
    corrected = BLOCK+PAGE;
    failed = BLOCK;
    assert(!scan(100, 0, 0, &p, copy) && critical(&p));
    failed = 0;
    h[70]++;
    assert(!scan(100, 0, 0, &p, copy) && critical(&p));
    h[70]--;
    assert(!scan(100, 0, 0, &p, copy) && !critical(&p) && p.blocks==1 && p.bad==1);
    assert(p.corrected[1]==2 && !memcmp(copy+BLOCK, h, BLOCK));
    metadata = 1;
    live_wdt = 1;
    assert(!confirm_feeder() && waited == 20);
    ping_count = 1;
    assert(confirm_feeder() && waited == 20);
    assert(!repair_ready() && !pauses);
    pause_requested = 1;
    assert(repair_ready());
    pause_error = 1;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases && !paused);
    pause_error = 0;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases && !paused);
    assert(pauses == 2 && resumes == 1);
    resume_error = 1;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases && resume_failed);
    paused = live_wdt = resume_error = resume_failed = pause_requested = 0;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases);
    metadata = 0;
    corrected = BLOCK;
    assert(verify_block(100, BLOCK, copy+BLOCK, 2, 0));
    h[70]++;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases);
    h[70]--;
    corrected = BLOCK+PAGE;
    failed = BLOCK+4*PAGE;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases);
    failed = 0;
    corrected = BLOCK;
    live_wdt = pause_requested = 1;
    assert(!refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && erases==1);
    assert(!paused && !resume_failed && resumes == 3);
    live_wdt = pause_requested = 0;
    assert(!scan(100, 0, 0, &p, NULL) && !critical(&p) && !p.bits);
    struct data_block plan[DATA_BLOCKS] = {0};
    data = marker = rw = 1;
    char *pages[] = {"axe-nand", "pages", "data", NULL};
    char *verify[] = {"axe-nand", "verify", "data", NULL};
    corrected = BLOCK+PAGE;
    assert(!unused_main(3, pages));
    assert(unused_main(3, verify) == 2);
    assert(!remounts && erases == 1 && rw);
    failed = DATA-PAGE;
    assert(scan_data(100, 0, NULL) == 1 && erases == 1);
    failed = 0;
    corrected = BLOCK+PAGE;
    rw = 0;
    assert(!data_plan(100, plan) && plan[1].mask == 2 && plan[1].marker);
    rw = 1;
    assert(refresh(100, BLOCK, plan[1].copy, 2, 1, 1) && erases == 1);
    rw = 0;
    erase_fail = 1;
    assert(refresh(100, BLOCK, plan[1].copy, 2, 1, 1) && erases == 1);
    erase_fail = 0;
    assert(!refresh(100, BLOCK, plan[1].copy, 2, 1, 1) && erases == 2 && marker);
    assert(!memcmp(h, copy+BLOCK, BLOCK));
    corrected = BLOCK+PAGE;
    corrupt = 1;
    assert(refresh(100, BLOCK, plan[1].copy, 2, 1, 1) && erases == 3);
    flash[BLOCK] ^= 1;
    free(plan[1].copy);
    marker = data = 0;
    short_write = 1;
    corrected = BLOCK+PAGE;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && erases==4);
    for (int i = OK; i <= OLD_DRIVER; i++) command(i);
    puts("PASS firmware plan: three reads, intermittent ECC union, tail and data mismatch");
    puts("PASS simulated repair data CLI: prompt, watchdog, device, RO, reboot guard and failures");
    puts("PASS simulated MTD: CRC, bad block, tail, ECC, OOB, RO guard, cleanmarker and short write");
}
