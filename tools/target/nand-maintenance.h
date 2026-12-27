/* SPDX-License-Identifier: GPL-2.0-only */
#include <sys/file.h>

static int data_mount(void)
{
    FILE *f = fopen("/proc/self/mountinfo", "r");
    char line[4096], dev[32], path[512], flags[256], fs[32], src[128], opts[256];
    int state = -1;
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        char *sep = strstr(line, " - ");
        if (!sep || !strchr(line, '\n') ||
            sscanf(line, "%*s %*s %31s %*s %511s %255s", dev, path, flags) != 3 ||
            sscanf(sep+3, "%31s %127s %255s", fs, src, opts) != 3)
            goto invalid;
        if (!strncmp(path, "/mnt/data/", 10)) goto invalid;
        if (strcmp(path, "/mnt/data") && strcmp(fs, "jffs2")) continue;
        if (state != -1 || strcmp(path, "/mnt/data") || strcmp(fs, "jffs2") ||
            strcmp(dev, "31:4") || strcmp(src, "mtd:nand-data")) goto invalid;
        if (!strncmp(flags, "ro", 2) && !strncmp(opts, "ro", 2)) state = 1;
        else if (!strncmp(flags, "rw", 2) && !strncmp(opts, "rw", 2)) state = 0;
        else goto invalid;
    }
    if (ferror(f)) goto invalid;
    fclose(f);
    return state;
invalid:
    fclose(f);
    return -1;
}

/* Request a dated recheck before the first write or the data RO remount. */
static int request_recheck(int mounted)
{
    if (mounted != 0) {
        fprintf(stderr, "Cannot persist recheck request; run axe-nand-health --refresh after reboot.\n");
        return 0;
    }
    const char *path = "/mnt/data/.axe-nand-recheck";
    struct stat st;
    if (mkdir(path, 0700) && (errno != EEXIST || lstat(path, &st) || !S_ISDIR(st.st_mode))) {
        perror("Cannot request NAND recheck; no erase");
        return -1;
    }
    return 0;
}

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
