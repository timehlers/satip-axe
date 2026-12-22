// SPDX-License-Identifier: GPL-2.0-only
// One private perf ring per existing VDR thread. No payload or stack capture.
#define _GNU_SOURCE
#include <dirent.h>
#include <err.h>
#include <errno.h>
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "vdr-map.h"

static struct {
    int fd, tid;
    struct perf_event_mmap_page *meta;
} threads[96];
static unsigned total, mapped;

static void hit(uint64_t ip)
{
    size_t lo = 0, hi = sizeof(symbols) / sizeof(*symbols);
    total++;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (symbols[mid].addr <= ip) lo = mid + 1;
        else hi = mid;
    }
    if (lo && ip - symbols[lo-1].addr < symbols[lo-1].size) {
        symbols[lo-1].hits++;
        mapped++;
    }
}

static int rank(const void *a, const void *b)
{
    const struct symbol *x = a, *y = b;
    return (int)y->hits - (int)x->hits;
}

static void collect(struct perf_event_mmap_page *m, size_t page)
{
    // Events are disabled before reading. Reject wrapped or incomplete runs.
    uint64_t end = m->data_head;
    __sync_synchronize();
    if (end >= page * 16) errx(1, "perf ring full");
    const char *data = (const char *)m + page;
    for (size_t pos = 0; pos < end;) {
        struct perf_event_header h;
        uint64_t ip;
        if (end - pos < sizeof h) errx(1, "short header");
        memcpy(&h, data + pos, sizeof h);
        if (h.type != PERF_RECORD_SAMPLE || h.size != sizeof h + sizeof ip ||
            h.size > end - pos) errx(1, "unexpected perf record %u", h.type);
        memcpy(&ip, data + pos + sizeof h, sizeof ip);
        hit(ip);
        pos += h.size;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2 || !*argv[1] || strspn(argv[1], "0123456789") != strlen(argv[1]))
        errx(1, "expected one VDR PID");
    char path[64];
    snprintf(path, sizeof path, "/proc/%s/task", argv[1]);
    DIR *dir = opendir(path);
    if (!dir) err(1, "opendir");
    struct perf_event_attr attr = {
        .size = PERF_ATTR_SIZE_VER0, .type = PERF_TYPE_SOFTWARE,
        .config = PERF_COUNT_SW_CPU_CLOCK, .sample_period = 10309278,
        .sample_type = PERF_SAMPLE_IP, .disabled = 1, .exclude_kernel = 1,
    };
    size_t page = sysconf(_SC_PAGESIZE), n = 0;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        int tid = atoi(entry->d_name);
        if (!tid) continue;
        if (n == sizeof threads / sizeof *threads) errx(1, "too many threads");
        int fd = syscall(SYS_perf_event_open, &attr, tid, -1, -1, 0);
        if (fd < 0 && errno == ESRCH) continue;
        if (fd < 0) err(1, "perf_event_open");
        void *m = mmap(NULL, page * 17, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m == MAP_FAILED) err(1, "perf mmap");
        threads[n].tid = tid;
        threads[n].fd = fd;
        threads[n++].meta = m;
    }
    closedir(dir);
    printf("Sampling %zu VDR threads for 30s (userspace only)\n", n);
    fflush(stdout);
    for (size_t i = 0; i < n; i++)
        if (ioctl(threads[i].fd, PERF_EVENT_IOC_ENABLE, 0)) err(1, "enable");
    sleep(30);
    for (size_t i = 0; i < n; i++)
        if (ioctl(threads[i].fd, PERF_EVENT_IOC_DISABLE, 0)) err(1, "disable");
    for (size_t i = 0; i < n; i++) {
        unsigned before = total;
        collect(threads[i].meta, page);
        if (total > before) printf("TID %d samples=%u\n", threads[i].tid, total-before);
    }
    printf("Mapped %u/%u user samples\n", mapped, total);
    if (!mapped) return 1;
    size_t count = sizeof symbols / sizeof *symbols;
    qsort(symbols, count, sizeof *symbols, rank);
    for (size_t i = 0; i < count && i < 20 && symbols[i].hits; i++)
        printf("%5.1f%% %.100s\n", symbols[i].hits * 100.0 / total, symbols[i].name);
    return 0;
}
