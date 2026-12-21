// SPDX-License-Identifier: GPL-2.0-only
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static int ramfs_test(void)
{
    struct stat st;
    char data[4];
    if (mount("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "size=8m,mode=1777"))
        return -1;
    int fd = open("/tmp/axe-check", O_CREAT | O_EXCL | O_RDWR, 0600);
    if (fd < 0 || write(fd, "test", 4) != 4 || pread(fd, data, 4, 0) != 4 ||
        memcmp(data, "test", 4))
        return -1;
    close(fd);
    unlink("/tmp/axe-check");
    if (mount("devtmpfs", "/mnt/dev", "devtmpfs", MS_NOSUID, NULL))
        return -1;
    int ok = !stat("/mnt/dev/null", &st) && S_ISCHR(st.st_mode) &&
             !stat("/mnt/dev/loop0", &st) && S_ISBLK(st.st_mode);
    return umount("/mnt/dev") || !ok ? -1 : 0;
}

static int sockets(void)
{
    int pair[2];
    char c;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) ||
        write(pair[0], "x", 1) != 1 || read(pair[1], &c, 1) != 1 || c != 'x')
        return -1;
    close(pair[0]);
    close(pair[1]);
    return 0;
}

static int module(void)
{
    int fd = open("/axe_probe.ko", O_RDONLY);
    if (fd < 0 || syscall(SYS_finit_module, fd, "", 0))
        return -1;
    close(fd);
    return syscall(SYS_delete_module, "axe_probe", O_NONBLOCK);
}

int main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "boot") || getppid() != 1) {
        fprintf(stderr, "axe-platform: internal init helper only. See axe-status.\n");
        return 2;
    }
    int failed = 0;
    setbuf(stdout, NULL);
    if (ramfs_test()) {
        perror("AXE tmpfs/devtmpfs/loop FAIL");
        failed = 1;
    } else puts("AXE tmpfs/devtmpfs/loop OK");
    if (sockets()) {
        perror("AXE UNIX FAIL");
        failed = 1;
    } else puts("AXE UNIX OK");
    if (module()) {
        perror("AXE module FAIL");
        failed = 1;
    } else puts("AXE module OK");
    return failed;
}
