// SPDX-License-Identifier: GPL-2.0-only
#include <time.h>

#define WDT_DIR "/sys/module/axe_wdt_reset/parameters/"
#define WDT_CTL "/dev/axe-wdt-maintenance"
static int resume_failed;
static time_t pause_deadline;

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
    /* A failed status read may follow a successful PAUSE. */
    if (close(ctl) || !runtime_active()) {
        resume_failed = 1;
        fprintf(stderr, "Cannot confirm watchdog recovery. Check axe-status.\n");
    }
    fprintf(stderr, "Watchdog pause not confirmed. No erase.\n");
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

/* The driver resets pings to zero on every arm, including RESUME. */
static int wait_for_ping(int fresh)
{
    unsigned baseline = 0;
    for (int i = 0; i <= 20; i++) {
        unsigned pings;
        FILE *f = fopen(WDT_DIR "pings", "r");
        int ok = f && fscanf(f, "%u", &pings) == 1;
        if (f) fclose(f);
        if (!ok || !runtime_active()) return 0;
        if (fresh && !i) baseline = pings;
        if (pings > baseline) return 1;
        if (i < 20) sleep(1);
    }
    return 0;
}

static int confirm_feeder(void)
{
    puts("Watchdog rearmed. Waiting up to 20 seconds for a feeder ping.");
    fflush(stdout);
    return wait_for_ping(0);
}
