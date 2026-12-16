// SPDX-License-Identifier: GPL-2.0-only
/* Host only: no access to real MTD devices. */
#define _GNU_SOURCE
#include <assert.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdio.h>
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

static FILE *mount_info(const char *path, const char *mode)
{
    assert(!strcmp(path, "/proc/self/mountinfo") && !strcmp(mode, "r"));
    FILE *f = tmpfile();
    assert(f);
    fprintf(f, "30 1 31:4 / /mnt/data ro,nosuid - jffs2 mtd:nand-data %s\n", rw ? "rw" : "ro");
    rewind(f);
    return f;
}

static int fake_ioctl(int fd, unsigned long op, void *arg)
{
    assert(fd == 100);
    if (op == MEMGETINFO) {
        *(struct mtd_info_user *)arg = (struct mtd_info_user){
            .type=MTD_NANDFLASH, .size=data ? DATA : SLOT, .erasesize=BLOCK, .writesize=PAGE, .oobsize=64 };
        return 0;
    }
    if (op == MEMGETBADBLOCK) return *(long long *)arg == 0;
    if (op == MEMERASE) {
        struct erase_info_user *e = arg;
        assert(e->start == BLOCK && e->length == BLOCK);
        memset(flash+BLOCK, 0xff, BLOCK);
        erases++;
        marker = 0;
        corrected = 0;
        return 0;
    }
    if (op == MEMWRITE) {
        struct mtd_write_req *r = arg;
        assert(r->start == BLOCK && r->mode == MTD_OPS_AUTO_OOB && !r->len);
        assert(r->ooblen == 8 && !memcmp((void *)(uintptr_t)r->usr_oob, cleanmarker, 8));
        assert(!marker && erased(flash+BLOCK, BLOCK));
        marker = 1;
        return 0;
    }
    assert(op == MEMREAD);
    struct mtd_read_req *r = arg;
    assert(r->len == PAGE && r->start+PAGE <= (data ? DATA : SLOT));
    memcpy((void *)(uintptr_t)r->usr_data, flash+r->start, PAGE);
    if (r->usr_oob) memset((void *)(uintptr_t)r->usr_oob, metadata ? 0 : 255, 64);
    if (r->usr_oob && marker && r->start == BLOCK)
        memcpy((uint8_t *)(uintptr_t)r->usr_oob+2, cleanmarker, 8);
    if (r->start == failed) {
        r->ecc_stats.uncorrectable_errors = 1;
        errno = EBADMSG;
        return -1;
    }
    if (r->start == corrected) {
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
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases);
    metadata = 0;
    corrected = BLOCK;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases);
    corrected = BLOCK+PAGE;
    failed = BLOCK+4*PAGE;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && !erases);
    failed = 0;
    assert(!refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && erases==1);
    assert(!scan(100, 0, 0, &p, NULL) && !critical(&p) && !p.bits);
    struct data_block plan[DATA_BLOCKS] = {0};
    data = marker = rw = 1;
    failed = DATA-PAGE;
    assert(scan_data(100, 0, plan) == 1 && erases == 1);
    failed = 0;
    corrected = BLOCK+PAGE;
    assert(!scan_data(100, 0, plan) && plan[1].mask == 2 && plan[1].marker);
    assert(refresh(100, BLOCK, plan[1].copy, 2, 1, 1) && erases == 1);
    rw = 0;
    assert(!refresh(100, BLOCK, plan[1].copy, 2, 1, 1) && erases == 2 && marker);
    assert(!memcmp(h, copy+BLOCK, BLOCK));
    free(plan[1].copy);
    marker = data = 0;
    short_write = 1;
    corrected = BLOCK+PAGE;
    assert(refresh(100, BLOCK, copy+BLOCK, 2, 0, 0) && erases==3);
    puts("PASS simulated MTD: CRC, bad block, tail, ECC, OOB, RO guard, cleanmarker and short write");
}
