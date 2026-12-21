// SPDX-License-Identifier: GPL-2.0-only
#define _GNU_SOURCE
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <unistd.h>

/* Keep the invoking shell and its SSH transport alive until cleanup ends. */
static pid_t parent_of(pid_t pid)
{
    char path[64], line[256];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char *end = fgets(line, sizeof(line), f) ? strrchr(line, ')') : NULL;
    fclose(f);
    int parent;
    return end && sscanf(end + 1, " %*c %d", &parent) == 1 ? parent : 0;
}

static void stop_users(int sig)
{
    pid_t keep[64];
    size_t n = 0;
    for (pid_t p = getpid(); p > 1 && n < 64; p = parent_of(p))
        keep[n++] = p;

    DIR *dir = opendir("/proc");
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        pid_t pid = atoi(entry->d_name);
        if (pid <= 1)
            continue;
        size_t i = 0;
        while (i < n && keep[i] != pid)
            i++;
        if (i == n)
            kill(pid, sig);
    }
    closedir(dir);
}

/* Never wait indefinitely for a task stuck in uninterruptible NFS I/O. */
static void attempt(const char *label, unsigned seconds, const char *cmd)
{
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        perror(label);
        return;
    }
    setpgid(pid, pid);
    for (unsigned i = 0; i < seconds * 10; i++) {
        int status;
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            if (status)
                fprintf(stderr, "AXE: %s incomplete; continuing\n", label);
            return;
        }
        if (done < 0 && errno != EINTR) {
            perror(label);
            return;
        }
        usleep(100000);
    }
    fprintf(stderr, "AXE: %s timed out; continuing\n", label);
    kill(-pid, SIGKILL);
}

static void shutdown_steps(void)
{
    stop_users(SIGTERM);
    sleep(5);
    stop_users(SIGKILL);
    attempt("SAT>IP stop", 7, "if [ -d /var/run/axe-satip/started ]; then /sbin/axe-satip stop --wait; fi");
    attempt("DVB unload", 5, "if [ -d /sys/module/idl4k_nim ]; then /sbin/axe-dvb unload --wait; fi");
    attempt("sync", 10, "/bin/busybox sync");
    attempt("media stop", 5, "/bin/axe-media stop");
    attempt("local unmount", 8, "/bin/umount -ar -t noproc,sysfs,devtmpfs,devpts,mqueue,rootfs,ramfs,nfs,nfs4");
    attempt("NFS unmount", 8, "/bin/umount -a -t nfs,nfs4");
    attempt("remaining NFS detach", 3, "/bin/umount -al -t nfs,nfs4");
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
    if (access("/etc/axe-stage", F_OK) || access("/proc/1/root/etc/axe-stage", F_OK) || chdir("/")) {
        perror("AXE shutdown requires the receiver initramfs");
        return 1;
    }
    int marker = open("/var/run/axe-shutdown", O_CREAT | O_WRONLY, 0600);
    if (marker >= 0)
        close(marker);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);
    fprintf(stderr, "AXE stopping processes and syncing filesystems for %s\n", argv[1]);
    shutdown_steps();
    fprintf(stderr, "AXE cleanup finished, requesting %s in 2 seconds\n", argv[1]);
    if (daemon(0, 0) < 0) {
        perror("AXE cannot detach shutdown; continuing");
    }
    sleep(1);
    /* Linux excludes PID 1 and the caller from this final sweep. */
    kill(-1, SIGKILL);
    sleep(1);
    reboot(!strcmp(argv[1], "halt") ? RB_HALT_SYSTEM : RB_AUTOBOOT);
    int saved = errno;
    int console = open("/dev/console", O_WRONLY | O_NOCTTY);
    if (console >= 0)
        dprintf(console, "AXE reboot syscall failed: %s\n", strerror(saved));
    return 1;
}
