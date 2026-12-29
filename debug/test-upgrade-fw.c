// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
enum wdt_fault { NORMAL, DEAD, NO_CTL, FORCED, PAUSE_FAIL, BAD_STATUS, RESUME_FAIL, NO_PING };
static enum wdt_fault wdt;
static int paused, resumes, leases, elapsed;
static int mock_access(const char *path, int mode)
{
    (void)mode;
    if (!strcmp(path,"/sys/module/axe_wdt_reset") ||
        (!strcmp(path,"/dev/axe-wdt-maintenance") && wdt!=NO_CTL) ||
        (!strcmp(path,"/etc/axe-usb-wdt") && wdt==FORCED)) return 0;
    errno=ENOENT;
    return -1;
}
static int mock_open(const char *path, int flags, ...)
{
    if (!strcmp(path,"/dev/null")) return open(path,flags);
    assert(!strcmp(path,"/dev/axe-wdt-maintenance") && !paused);
    leases++;
    return 101;
}
static ssize_t mock_control(int fd, const void *buf, size_t n)
{
    assert(fd==101 && n==6);
    if (!memcmp(buf,"PAUSE\n",6)) {
        if (wdt==PAUSE_FAIL) return -1;
        paused=1;
    } else {
        assert(!memcmp(buf,"RESUME",6) && paused);
        resumes++;
        if (wdt==RESUME_FAIL) return -1;
        paused=0;
    }
    return 6;
}
static int mock_close(int fd)
{
    if (fd!=101) return close(fd);
    paused=0;
    return 0;
}
#define open mock_open
#define close mock_close
#define write mock_control
#define access mock_access
#define sleep(n) ((void)(elapsed+=(n)))
enum data_fault { READY, RO, NO_MARKER, NO_REMOUNT, STILL_RW, NO_RESTORE, STILL_RO, MIXED };
static enum data_fault scenario;
static int step;
static FILE *mount_info(const char *path, const char *mode)
{
    assert(!strcmp(mode, "r"));
    if (strcmp(path, "/proc/self/mountinfo")) {
        FILE *s=tmpfile();
        assert(s);
        if (strstr(path,"/data_stats")) fputs("erases=0 markers=0 errors=0\n",s);
        else if (!strcmp(path,"/tmp/axe-runtime-wdt"))
            fprintf(s,"active pid=%d interval=15 timeout=86\n",wdt==DEAD ? 0 : getpid());
        else if (strstr(path,"/runtime")) fputs("Y\n",s);
        else if (strstr(path,"/armed")) fputs(paused ? "N\n" : "Y\n",s);
        else if (strstr(path,"/paused")) fputs(paused && wdt!=BAD_STATUS ? "Y\n" : "N\n",s);
        else if (strstr(path,"/pings")) fprintf(s,"%d\n",wdt!=NO_PING && elapsed>=2);
        else assert(0);
        rewind(s);
        return s;
    }
    const char *flags = scenario == RO || (step == 3 && scenario != STILL_RW) ||
                        (step == 4 && scenario == STILL_RO) ? "ro" : "rw";
    FILE *f = tmpfile();
    assert(f);
    fprintf(f, "30 1 31:4 / /mnt/data %s,nosuid - jffs2 mtd:nand-data %s\n",
            flags, step == 4 && scenario == MIXED ? "ro" : flags);
    rewind(f);
    return f;
}
static int marker(const char *path, mode_t mode)
{
    assert(!strcmp(path, "/mnt/data/.axe-nand-recheck") && mode == 0700 && step == 0);
    if (scenario == NO_MARKER) { errno = ENOSPC; return -1; }
    step = 1;
    return 0;
}
static int remount_data(unsigned long flags)
{
    if (step == 3) {
        assert(flags == (MS_REMOUNT | MS_NODEV | MS_NOSUID | MS_NOEXEC));
        if (scenario == NO_RESTORE) { errno = EIO; return -1; }
        step = 4;
        return 0;
    }
    assert(step == 2 && flags == (MS_REMOUNT | MS_RDONLY | MS_NODEV | MS_NOSUID | MS_NOEXEC));
    if (scenario == NO_REMOUNT) { errno = EBUSY; return -1; }
    step = 3;
    return 0;
}
#define fopen mount_info
#define mkdir marker
#define sync() do { assert(step == 1); step = 2; } while (0)
#define mount(src, path, fs, flags, opts) remount_data(flags)
static int fake_ioctl(int, unsigned long, void *);
static ssize_t fake_program(int, const void *, size_t, off_t);
#define ioctl fake_ioctl
#define pwrite fake_program
#define main updater_main
#include "../tools/target/upgrade-fw.c"
#undef main

static unsigned erases, writes;
static uint8_t flash[PAGE*2], image[PAGE+1];
enum fault { OK, ERASE, SHORT, CORRUPT, ECC, SHORT_READ, CLEAN_ERRNO, BAD_MSG };
static enum fault fault;

static int fake_ioctl(int fd, unsigned long op, void *arg)
{
    assert(policy!=REQUIRE_PAUSE || paused);
    assert(fd == 100);
    if (op == MEMERASE) {
        struct erase_info_user *e = arg;
        assert(e->start == erases*BLOCK && e->length == BLOCK && !writes);
        if (fault == ERASE) { errno = EIO; return -1; }
        erases++;
        return 0;
    }
    assert(op == MEMREAD && writes == 2);
    struct mtd_read_req *r = arg;
    assert(r->len == PAGE && r->start <= PAGE);
    if (fault == ECC) r->ecc_stats.corrected_bitflips = 1;
    memcpy((void *)(uintptr_t)r->usr_data, flash+r->start, PAGE);
    if (fault == SHORT_READ) r->len--;
    if (fault == CLEAN_ERRNO) { errno = EUCLEAN; return -1; }
    if (fault == BAD_MSG) { errno = EBADMSG; return -1; }
    return 0;
}

static ssize_t fake_program(int fd, const void *buf, size_t n, off_t pos)
{
    assert(policy!=REQUIRE_PAUSE || paused);
    assert(fd == 100 && erases == SLOT/BLOCK && n == PAGE && writes < 2);
    assert(pos == writes*PAGE);
    memcpy(flash+pos, buf, n);
    writes++;
    if (fault == CORRUPT) flash[pos] ^= 1;
    return fault == SHORT ? PAGE-1 : PAGE;
}

static void check_env(const char *entry, size_t length, int expected)
{
    uint8_t env[ENV_BYTES] = {0};
    memcpy(env + 4, entry, length);
    uint32_t crc = crc32(0, env + 4, ENV_BYTES - 4);
    memcpy(env, &crc, 4);
    assert(boot_slot(env) == expected);
    env[0] ^= 1;
    assert(!boot_slot(env));
}

static void check_cleanup(void)
{
    assert(!paused && leases==1);
    assert(resumes==(wdt!=PAUSE_FAIL && wdt!=BAD_STATUS));
    if (!resumes) assert(!erases && !writes);
    else assert(elapsed==2);
}

static void test_guard(void)
{
    assert(upgrade_ready() && !leases);
    assert(wait_for_ping(1) && elapsed==2);
    assert(!wait_for_ping(1) && elapsed==22);
    elapsed=0;
    policy=REQUIRE_OFF;
    assert(!upgrade_ready());
    policy=REQUIRE_PAUSE;
    for (wdt=DEAD;wdt<=FORCED;wdt++) assert(!upgrade_ready());
    for (wdt=NORMAL;wdt<=NO_PING;wdt++) {
        if (wdt>=DEAD && wdt<=FORCED) continue;
        for (fault=OK;fault<=(wdt==NORMAL ? BAD_MSG : OK);fault++) {
            fflush(NULL);
            pid_t child=fork();
            assert(child>=0);
            if (!child) {
                assert(upgrade_ready() && !leases);
                assert(!atexit(check_cleanup));
                begin_pause();
                program(100,image,sizeof image);
                verify_slot(100,0,image,sizeof image,(uint8_t[SLOT/BLOCK]){0});
                finish_pause();
                exit(0);
            }
            int status;
            assert(waitpid(child,&status,0)==child && WIFEXITED(status));
            assert(WEXITSTATUS(status)==(wdt==NORMAL && fault==OK ? 0 : 1));
        }
    }
    policy=READ_ONLY;
    wdt=NORMAL;
    puts("PASS watchdog guards, pause, recovery on write/readback errors and missing ping");
    fflush(stdout);
}

int main(void)
{
    test_guard();
    for (scenario = READY; scenario <= MIXED; scenario++) {
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            prepare_data();
            assert(step == 3);
            restore_data();
            assert(step == 4);
            _exit(0);
        }
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
        assert(WEXITSTATUS(status) == (scenario == READY ? 0 : 1));
    }
#define CHECK_ENV(text, slot) check_env(text, sizeof(text), slot)
#define FW2 "bootcmd=run updatefw;nboot.jffs2 $load_addr fw2-nand0"
    CHECK_ENV("silent=1\0" FW2 "\0load_addr=0x84000000", 2);
    CHECK_ENV("bootcmd=run updatefw; nboot.jffs2 $load_addr fw1-nand0;", 1);
    CHECK_ENV(FW2 "\0" FW2, 0);
    CHECK_ENV(FW2 " fw1-nand0", 0);
    CHECK_ENV("bootcmd=run custom", 0);
    CHECK_ENV("silent=1", 0);
    for (int saved = 0; saved <= 2; saved++) {
        for (unsigned target = 1; target <= 2; target++) {
            pid_t child = fork();
            assert(child >= 0);
            if (!child) {
                const char *answer = confirmation(target, saved);
                if (saved == (int)target)
                    assert(!strcmp(answer, target == 1 ? "ERASE-DEFAULT-fw1" : "ERASE-DEFAULT-fw2"));
                else
                    assert(!strcmp(answer, target == 1 ? "ERASE-fw1" : "ERASE-fw2"));
                _exit(0);
            }
            int status;
            assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
            assert(WEXITSTATUS(status) == (saved ? 0 : 1));
        }
    }
    uint8_t bad[SLOT/BLOCK] = {0};
    int fd = open("/dev/null", O_RDONLY);
    assert(fd >= 0);
    for (unsigned slot = 1; slot <= 2; slot++)
        assert(!expected_device(fd, slot, 1) && !expected_device(fd, slot, 0));
    close(fd);
    for (fault = OK; fault <= BAD_MSG; fault++) {
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            program(100, image, sizeof image);
            verify_slot(100, 0, image, sizeof image, bad);
            _exit(0);
        }
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status));
        assert(WEXITSTATUS(status) == (fault == OK ? 0 : 1));
    }
    puts("PASS simulated upgrade: device rejection, erase order, padding, erase failure, short I/O, corruption, ECC");
}
