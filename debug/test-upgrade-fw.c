// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <assert.h>
#include <sys/ioctl.h>
#include <unistd.h>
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

int main(void)
{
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
