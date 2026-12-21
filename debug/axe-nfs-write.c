// SPDX-License-Identifier: GPL-2.0-only
// Run on an idle receiver. No global sync, mount changes or existing files.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define NFS_MAGIC 0x6969
#define CHUNK (128 * 188)
static unsigned char buf[262144];
static char paths[4][64];
#ifdef AXE_LEGACY
// The shell owns the temporary directory and handles interruption.
static void finish(int status)
{
    fflush(NULL);
    _exit(status);
}
#else
#define finish exit
static volatile sig_atomic_t interrupted;

static void stop(int sig) { interrupted = sig; }

static void cleanup(void)
{
    for (int i = 0; i < 4; i++)
        if (paths[i][0] && unlink(paths[i]))
            perror(paths[i]);
}
#endif

static void check(int failed, const char *what)
{
    if (failed) {
        perror(what);
        finish(1);
    }
#ifndef AXE_LEGACY
    if (interrupted)
        finish(128 + interrupted);
#endif
}

static double now(void)
{
    struct timespec ts;
    check(clock_gettime(CLOCK_MONOTONIC, &ts), "clock");
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

#ifdef AXE_PROFILE
#include "axe-nfs-profile.h"
#endif

struct cpu { unsigned long long busy, sys, wait, total, irq, soft; };

#ifdef AXE_TASKS
#include "axe-nfs-tasks.h"
#endif

static struct cpu cpu(void)
{
    FILE *f = fopen("/proc/stat", "r");
    check(!f, "proc/stat");
    unsigned long long u, n, s, idle, wait, irq, soft, steal;
    if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               &u, &n, &s, &idle, &wait, &irq, &soft, &steal) != 8)
        finish(1);
    fclose(f);
    unsigned long long busy = u+n+s+irq+soft+steal;
    return (struct cpu){busy, s+irq+soft, wait, busy+idle+wait, irq, soft};
}

static int deadline_us(int round)
{
    int us = round * 16000;
#ifdef AXE_TICK_SWEEP
    // Visit all 16 phases of a 4 ms tick twice per 32 rounds, without drift.
    int phase = (round + 8) % 32;
    us += ((phase < 16 ? phase : 31 - phase) - 8) * 250;
#endif
    return us;
}

static void run(int bulk, int block, int discard)
{
    int files = bulk ? 1 : 4;
    int rounds = bulk ? 256 : 768;
    int size = bulk ? sizeof(buf) : CHUNK;
    int fd[4];
#ifdef AXE_TICK_SWEEP
    unsigned phases[4] = {0};
#endif
#ifdef AXE_TASKS
    fprintf(stderr, "Block %d: opening files\n", block);
#else
    printf("%s files=%d block=%d ", discard ? "null" : "NFS", files, block);
#endif
    fflush(stdout);
    for (int i = 0; i < files; i++) {
        if (discard)
            fd[i] = open("/dev/null", O_WRONLY);
        else {
            char name[] = ".axe-write-XXXXXX";
            fd[i] = mkstemp(name);
            if (fd[i] >= 0)
                strcpy(paths[i], name);
        }
        check(fd[i] < 0, "open");
    }
#ifdef AXE_TASKS
    fprintf(stderr, "Reading initial task counters\n");
    snapshot(&first);
    fprintf(stderr, "Tasks=%d, writing for ~12 s then flushing\n", first.count);
#endif
#ifdef AXE_PROFILE
    profile_start();
#endif
    struct cpu a = cpu();
    double start = now(), worst = 0, behind = 0;
    for (int r = 0; r < rounds; r++) {
        // Four interleaved streams, one 24,064-byte chunk each per 16 ms.
        if (!bulk) {
            double left = start + deadline_us(r) * 1e-6 - now();
            if (left > 0)
                usleep((unsigned)(left * 1e6));
        }
        double t = now();
#ifdef AXE_TICK_SWEEP
        phases[(unsigned long long)((t-start)*1000) % 4]++;
#endif
        for (int i = 0; i < files; i++)
            for (int j = 0; j < size; j += block) {
                ssize_t n = write(fd[i], buf+j, block);
                check(n < 0, "write");
                if (n != block) {
                    fprintf(stderr, "short write: %zd/%d\n", n, block);
                    finish(1);
                }
            }
        double end = now();
        if (end-t > worst) worst = end-t;
        double lag = end-start-deadline_us(r+1)*1e-6;
        if (!bulk && lag > behind) behind = lag;
    }
    double written = now();
    for (int i = 0; i < files; i++) {
        if (!discard)
            check(fsync(fd[i]), "fsync");
        check(close(fd[i]), "close");
    }
    double end = now();
    struct cpu b = cpu();
#ifdef AXE_TASKS
    fprintf(stderr, "Flush complete, reading final counters\n");
    profile_end(rounds * files * (size / block));
    snapshot(&last);
    fflush(stdout);
    printf("%s files=%d block=%d ", discard ? "null" : "NFS", files, block);
#endif
    double pct = b.total > a.total ? 100.0 / (b.total-a.total) : 0;
    double mbits = rounds*files*size*8e-6;
    printf("write=%.2f total=%.2f Mbit/s busy=%.1f%% kernel=%.1f%% iowait=%.1f%% max_batch=%.1fms lag=%.1fms flush=%.1fms\n",
           mbits/(written-start), mbits/(end-start), (b.busy-a.busy)*pct,
           (b.sys-a.sys)*pct, ((double)b.wait-a.wait)*pct,
           worst*1000, behind*1000, (end-written)*1000);
#ifdef AXE_TASKS
    report_tasks(a, b);
#elif defined(AXE_PROFILE)
    profile_end(rounds * files * (size / block));
#endif
#ifdef AXE_TICK_SWEEP
    printf("Batch starts modulo 4 ms (1 ms bins): %u %u %u %u\n",
           phases[0], phases[1], phases[2], phases[3]);
#endif
    for (int i = 0; !discard && i < files; i++) {
        check(unlink(paths[i]), paths[i]);
        paths[i][0] = 0;
    }
}

int main(int argc, char **argv)
{
    static const char entered[] = "NFS probe: entered main\n";
    if (write(STDERR_FILENO, entered, sizeof(entered)-1) < 0) return 1;
#ifdef AXE_TASKS
    if (argc < 3) return 2;
    stat_paths = argv + 2;
    for (char **p = stat_paths; *p; p++) {
        if (strncmp(*p, "/proc/", 6)) return 2;
        size_t digits = strspn(*p + 6, "0123456789");
        if (!digits || strcmp(*p + 6 + digits, "/stat")) return 2;
    }
#else
    if (argc > 2) return 2;
#endif
    check(chdir(argc >= 2 ? argv[1] : "/mnt/mnt/axe-vdr-2.8.4/video"), "NFS video directory");
    fprintf(stderr, "Checking NFS and free space\n");
    struct statfs fs;
    struct statvfs space;
    check(statfs(".", &fs) || statvfs(".", &space), "filesystem");
    if (fs.f_type != NFS_MAGIC || (double)space.f_bavail*space.f_frsize < 256*1024*1024) {
        fprintf(stderr, "Requires NFS and at least 256 MiB available.\n");
        return 1;
    }
#ifndef AXE_LEGACY
    fprintf(stderr, "Installing cleanup handlers\n");
    if (atexit(cleanup)) return 1;
    signal(SIGINT, stop);
    signal(SIGTERM, stop);
    signal(SIGHUP, stop);
#endif
    fprintf(stderr, "Preparing 256 KiB from /dev/urandom\n");
    int random = open("/dev/urandom", O_RDONLY);
    check(random < 0, "urandom");
    for (size_t i = 0; i < sizeof(buf); i += 256)
        check(read(random, buf+i, 256) != 256, "random data");
    close(random);
    fprintf(stderr, "Checking clock and CPU counters\n");
    (void)now();
    (void)cpu();
    fprintf(stderr, "Ready\n");
#ifdef AXE_PROFILE
#ifdef AXE_TICK_SWEEP
    puts("Tick sweep: 15.75 to 16.25 ms between scheduled batches (mean 16 ms).");
#endif
    puts("4 interleaved streams at 48.128 Mbit/s; total includes final flush.");
    run(0, CHUNK, 0);
    run(0, 188, 0);
#ifdef AXE_LEGACY
    finish(0);
#endif
#else
    puts("Bulk then 4 interleaved streams at 48.128 Mbit/s; total includes final flush.");
    run(1, sizeof(buf), 0);
    run(0, CHUNK, 0);
    run(0, 188, 0);
#ifdef AXE_LEGACY
    run(0, 188, 1);
    finish(0);
#else
    if (argc == 1) run(0, 188, 1);
#endif
#endif
    return 0;
}
