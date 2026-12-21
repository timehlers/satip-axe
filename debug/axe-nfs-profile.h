// SPDX-License-Identifier: GPL-2.0-only
// Build axe-nfs-write.c with -DAXE_PROFILE. Sample only this thread in kernel mode.
#include <linux/perf_event.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>

static struct rusage before;
#ifndef AXE_LEGACY
static int event;
static struct perf_event_mmap_page *meta;
static size_t page, capacity;
#endif

static void profile_start(void)
{
#ifndef AXE_LEGACY
    struct perf_event_attr attr = {
        .size = PERF_ATTR_SIZE_VER0, .type = PERF_TYPE_SOFTWARE,
        .config = PERF_COUNT_SW_CPU_CLOCK, .sample_period = 2631579,
        .sample_type = PERF_SAMPLE_IP, .disabled = 1, .exclude_user = 1,
    };
    page = sysconf(_SC_PAGESIZE);
    capacity = page * 32;
    event = syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
    if (event < 0)
        perror("perf_event_open");
    else {
        meta = mmap(NULL, page + capacity, PROT_READ | PROT_WRITE, MAP_SHARED, event, 0);
        if (meta == MAP_FAILED || ioctl(event, PERF_EVENT_IOC_ENABLE, 0)) {
            perror("perf setup");
            if (meta != MAP_FAILED) munmap(meta, page + capacity);
            close(event);
            event = -1;
        }
    }
#endif
    check(getrusage(RUSAGE_SELF, &before), "getrusage");
}

#ifndef AXE_LEGACY
static int compare_ip(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static void report_samples(const unsigned char *data, size_t length)
{
    static uint64_t ips[8192];
    unsigned count = 0;
    while (length) {
        struct perf_event_header h;
        if (length < sizeof(h)) goto incomplete;
        memcpy(&h, data, sizeof(h));
        if (h.size > length || h.size < sizeof(h)) goto incomplete;
        if (h.type == PERF_RECORD_SAMPLE) {
            if (h.size != sizeof(h) + 8 || count >= 8192) goto incomplete;
            memcpy(&ips[count++], data + sizeof(h), 8);
        } else if (h.type == PERF_RECORD_LOST || h.type == PERF_RECORD_THROTTLE)
            goto incomplete;
        length -= h.size;
        data += h.size;
    }
    printf("Kernel samples=%u\n", count);
    if (!count) return;
    qsort(ips, count, sizeof(ips[0]), compare_ip);
    FILE *f = fopen("/proc/kallsyms", "r");
    if (!f) { perror("kallsyms"); return; }
    // Walk the sorted built-in text once; exclude separately loaded modules.
    struct { char name[128]; unsigned hits; } top[15] = {0};
    char line[512], name[128], last[128] = "", type;
    unsigned long long addr;
    unsigned pos = 0, mapped = 0;
    while (pos < count && fgets(line, sizeof(line), f)) {
        if (strchr(line, '[') || sscanf(line, "%llx %c %127s", &addr, &type, name) != 3 ||
            !addr || !strchr("tTwW", type)) continue;
        unsigned start = pos;
        while (pos < count && ips[pos] < addr) pos++;
        if (*last && pos > start) {
            unsigned hits = pos - start;
            mapped += hits;
            for (int j = 0; j < 15; j++) {
                if (hits <= top[j].hits) continue;
                memmove(top+j+1, top+j, (14-j) * sizeof(top[0]));
                strcpy(top[j].name, last);
                top[j].hits = hits;
                break;
            }
        }
        strcpy(last, name);
    }
    fclose(f);
    printf("Mapped=%u/%u\n", mapped, count);
    for (int i = 0; i < 15 && top[i].hits; i++)
        printf("%5.1f%% %s\n", 100.0 * top[i].hits / count, top[i].name);
    return;
incomplete:
    puts("Incomplete perf data; ignoring profile");
}
#endif

static void profile_end(int calls)
{
    struct rusage after;
    check(getrusage(RUSAGE_SELF, &after), "getrusage");
    double us = (after.ru_stime.tv_sec - before.ru_stime.tv_sec) * 1e6 +
                after.ru_stime.tv_usec - before.ru_stime.tv_usec;
    printf("Process system CPU including flush: %.3fs for %d writes\n", us/1e6, calls);
#ifdef AXE_TASKS
    printf("Writer user CPU: %.3fs\n", (after.ru_utime.tv_sec - before.ru_utime.tv_sec)
           + (after.ru_utime.tv_usec - before.ru_utime.tv_usec) / 1e6);
#endif
#ifndef AXE_LEGACY
    if (event < 0) return;
    // Disable the sole producer before reading its 64-bit cursor on SH4.
    check(ioctl(event, PERF_EVENT_IOC_DISABLE, 0), "perf disable");
    uint64_t head = meta->data_head;
    if (head < capacity - 64)
        report_samples((unsigned char *)meta + page, head);
    else
        puts("Sample ring full; ignoring profile");
    munmap(meta, page + capacity);
    close(event);
#endif
}
