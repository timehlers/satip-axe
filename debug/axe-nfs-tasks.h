// SPDX-License-Identifier: GPL-2.0-only
// Build with AXE_TASKS, AXE_PROFILE, AXE_TICK_SWEEP and AXE_LEGACY (no perf).

#if !defined(AXE_LEGACY) || !defined(AXE_PROFILE)
#error "Task comparison requires the no-perf legacy profile"
#endif

struct task_cpu {
    int pid, kernel;
    unsigned long long start, ticks;
    char name[32];
};

struct snapshot {
    struct task_cpu tasks[512];
    int count, missed;
};

static struct snapshot first, last;
static char **stat_paths;

static int parse_task(char *line, struct task_cpu *t)
{
    char *left = strchr(line, '('), *right = strrchr(line, ')');
    if (!left || !right || right <= left || sscanf(line, "%d", &t->pid) != 1)
        return 0;
    *right = 0;
    snprintf(t->name, sizeof(t->name), "%s", left + 1);
    unsigned long flags;
    unsigned long long user, sys;
    // /proc/PID/stat: flags (9), utime/stime (14/15), starttime (22).
    if (sscanf(right + 1, " %*s %*s %*s %*s %*s %*s %lu %*s %*s %*s %*s "
               "%llu %llu %*s %*s %*s %*s %*s %*s %llu",
               &flags, &user, &sys, &t->start) != 4)
        return 0;
    t->kernel = !!(flags & 0x00200000UL); // PF_KTHREAD on both AXE kernels
    t->ticks = user + sys;
    return 1;
}

static void snapshot(struct snapshot *s)
{
    // Both endpoints use the same shell-expanded list. Ignore new processes.
    s->count = s->missed = 0;
    int self = getpid();
    for (char **path = stat_paths; *path; path++) {
        if (atoi(*path + 6) == self) continue;
        char line[1024];
        int fd = open(*path, O_RDONLY);
        ssize_t n = fd < 0 ? -1 : read(fd, line, sizeof(line)-1);
        if (fd >= 0) close(fd);
        if (n <= 0 || s->count >= 512) {
            s->missed++;
            continue;
        }
        line[n] = 0;
        if (parse_task(line, &s->tasks[s->count]))
            s->count++;
        else
            s->missed++;
    }
    if (!s->count) {
        fprintf(stderr, "No readable task counters\n");
        finish(1);
    }
}

static void report_tasks(struct cpu a, struct cpu b)
{
    double hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0) finish(1);
    unsigned long long totals[2] = {0};
    int matched = 0;
    for (int i = 0; i < last.count; i++) {
        struct task_cpu *t = &last.tasks[i];
        for (int j = 0; j < first.count; j++) {
            struct task_cpu *p = &first.tasks[j];
            if (t->pid != p->pid || t->start != p->start || t->ticks < p->ticks)
                continue;
            matched++;
            t->ticks -= p->ticks;
            totals[t->kernel] += t->ticks;
            if (t->ticks)
                printf("  %s %d %s %.3fs\n", t->kernel ? "K" : "P",
                       t->pid, t->name, t->ticks / hz);
            break;
        }
    }
    printf("CPU busy=%.3fs irq=%.3fs softirq=%.3fs kthreads=%.3fs other_processes=%.3fs "
           "unmatched=%d/%d missed=%d/%d\n",
           (b.busy-a.busy)/hz, (b.irq-a.irq)/hz, (b.soft-a.soft)/hz,
           totals[1]/hz, totals[0]/hz, first.count-matched, last.count-matched,
           first.missed, last.missed);
}
