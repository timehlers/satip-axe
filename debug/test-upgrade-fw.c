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
enum data_fault { READY, RO, NO_MARKER, NO_REMOUNT, STILL_RW, NO_RESTORE, STILL_RO, MIXED };
static enum data_fault scenario;
static int step;
static FILE *mount_info(const char *path, const char *mode)
{
    if (strcmp(path, "/proc/self/mountinfo")) return fopen(path, mode);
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

int main(void)
{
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
