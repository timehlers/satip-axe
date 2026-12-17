// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <unistd.h>

/* Stage initramfs only: do not detach busy mounts or force a reset. */
static int detach(const char *dir)
{
    int fd = open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return -1;
    if (syncfs(fd)) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    close(fd);
    /* Both directories exist in the initramfs even without a mount. */
    if (!umount(dir) || errno == EINVAL)
        return 0;
    return -1;
}

/* Only signal the server applet, never dbclient/scp in dropbearmulti. */
static void stop_ssh(void)
{
    DIR *dir = opendir("/proc");
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        char path[64], arg[64];
        int pid = atoi(entry->d_name);
        if (pid <= 1)
            continue;
        snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
        int fd = open(path, O_RDONLY);
        if (fd < 0)
            continue;
        ssize_t n = read(fd, arg, sizeof(arg));
        close(fd);
        if (n >= (ssize_t)sizeof("/bin/dropbear") &&
            !memcmp(arg, "/bin/dropbear", sizeof("/bin/dropbear")))
            kill(pid, SIGTERM);
    }
    closedir(dir);
}

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "halt") && strcmp(argv[1], "reboot"))) {
        fprintf(stderr, "usage: axe-power halt|reboot\n");
        return 2;
    }
    /* Retain the wrapper's lock across daemon() and the delayed reset.
     * Direct invocations must acquire the same lock themselves. */
    int fd = open("/var/run/axe-nand.lock", O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
    struct stat a, b;
    if (fd < 0 || fstat(fd, &a))
        return 1;
    if (!fstat(7, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino)
        fd = 7;
    if (flock(fd, LOCK_EX | LOCK_NB)) {
        perror("NAND busy, retry shutdown later");
        return 1;
    }
    if (chdir("/") || detach("/mnt/data")) {
        perror("AXE stop cancelled: /mnt/data");
        return 1;
    }
    if (detach("/mnt/axe-control")) {
        perror("AXE stop cancelled: /mnt/axe-control");
        return 1;
    }
    sync();
    fprintf(stderr, "AXE filesystems detached, requesting %s in 2 seconds\n", argv[1]);
    /* Return the SSH command and release its pipes before networking stops. */
    signal(SIGHUP, SIG_IGN);
    if (daemon(0, 0) < 0) {
        perror("AXE cannot detach shutdown");
        return 1;
    }
    sleep(1);
    stop_ssh();
    sleep(1);
    reboot(!strcmp(argv[1], "halt") ? RB_HALT_SYSTEM : RB_AUTOBOOT);
    int saved = errno;
    int console = open("/dev/console", O_WRONLY | O_NOCTTY);
    if (console >= 0)
        dprintf(console, "AXE reboot syscall failed: %s\n", strerror(saved));
    return 1;
}
