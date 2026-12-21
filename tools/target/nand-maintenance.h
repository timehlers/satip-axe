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

static int blocked(const char *reason)
{
    fprintf(stderr, "NAND maintenance blocked: %s\n", reason);
    return 0;
}

static int maintenance_checks(void)
{
    unsigned errors;
    FILE *f = fopen("/sys/module/axe_flex_ro/parameters/data_stats", "r");
    if (!f) return blocked("Cannot read FLEX data_stats.");
    int ok = fscanf(f, "erases=%*u markers=%*u errors=%u", &errors) == 1 && !errors;
    fclose(f);
    if (!ok) return blocked("FLEX data_stats invalid or errors recorded. Check dmesg.");
    if (!absent("/var/run/axe-nand-reboot"))
        return blocked("Previous maintenance requires reboot. Check its result first.");
    if (!absent("/mnt/axe-control/axe.safe"))
        return blocked("Recovery mode. Check axe-status.");
    if (!absent("/dev/watchdog") || !absent("/dev/watchdog0"))
        return blocked("Watchdog device present or inaccessible. Check axe-status.");
    return 1;
}

static int maintenance_ready(void)
{
    if (!maintenance_checks()) return 0;
    if (!absent("/etc/axe-usb-wdt"))
        return blocked("USB-WDT image forces runtime supervision. Boot the standard USB image "
                       "(without -wdt) with WATCHDOG_RUNTIME=\"no\" in /etc/sysconfig/config. "
                       "Do not kill the feeder.");
    if (!absent("/sys/module/axe_wdt_reset"))
        return blocked("Watchdog module loaded. Set WATCHDOG_RUNTIME=\"no\" in "
                       "/etc/sysconfig/config and reboot. Do not kill the feeder.");
    FILE *f = fopen("/tmp/axe-runtime-wdt", "r");
    if (!f) return blocked("Cannot read runtime watchdog startup status.");
    char state[32];
    int ok = fgets(state, sizeof state, f) && !strcmp(state, "off\n");
    fclose(f);
    return ok || blocked("Runtime watchdog startup status is not 'off'. Check axe-status. "
                         "Boot normally with WATCHDOG_RUNTIME=\"no\" before maintenance.");
}

static int mark_scan_stale(void)
{
    int fd = open("/var/run/axe-nand-stale", O_CREAT | O_WRONLY | O_NOFOLLOW, 0600);
    return fd < 0 ? -1 : close(fd);
}
