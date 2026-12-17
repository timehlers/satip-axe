/* SPDX-License-Identifier: GPL-2.0-only */
#include <sys/file.h>

static int nand_lock(void)
{
    int fd = open("/var/run/axe-nand.lock", O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB)) {
        perror("axe-nand lock");
        return -1;
    }
    return fd;
}

static int absent(const char *path)
{
    return access(path, F_OK) && errno == ENOENT;
}

static int maintenance_ready(void)
{
    unsigned errors;
    FILE *f = fopen("/sys/module/axe_flex_ro/parameters/data_stats", "r");
    if (!f) return 0;
    int ok = fscanf(f, "erases=%*u markers=%*u errors=%u", &errors) == 1 && !errors;
    fclose(f);
    if (!ok || !absent("/var/run/axe-nand-reboot") ||
        !absent("/dev/watchdog") || !absent("/dev/watchdog0") ||
        !absent("/sys/module/axe_wdt_reset") ||
        !absent("/mnt/axe-control/axe.safe")) return 0;
    f = fopen("/tmp/axe-runtime-wdt", "r");
    if (!f) return 0;
    char state[32];
    ok = fgets(state, sizeof state, f) && !strcmp(state, "off\n");
    fclose(f);
    return ok;
}

static int mark_scan_stale(void)
{
    int fd = open("/var/run/axe-nand-stale", O_CREAT | O_WRONLY | O_NOFOLLOW, 0600);
    return fd < 0 ? -1 : close(fd);
}
