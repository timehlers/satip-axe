/* Stream the kernel ring without consuming other readers' messages. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc != 1) {
        fprintf(stderr, "Usage: %s (stream kernel messages)\n", argv[0]);
        return 2;
    }
    char buf[8192];
    struct pollfd log = { .fd = open("/dev/kmsg", O_RDONLY), .events = POLLIN };
    if (log.fd < 0) {
        perror("/dev/kmsg");
        return 1;
    }
    for (;;) {
        int ready = poll(&log, 1, 5000);
        if (ready < 0) {
            if (errno == EINTR) continue;
            perror("poll kmsg");
            return 1;
        }
        if (!ready) {
            struct timespec now;
            if (clock_gettime(CLOCK_BOOTTIME, &now)) return 1;
            printf("# heartbeat uptime=%lld\n", (long long)now.tv_sec);
        } else {
            /* An overrun also sets POLLERR. read advances to the oldest record. */
            ssize_t n = read(log.fd, buf, sizeof(buf));
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && errno == EPIPE)
                puts("# kmsg overrun: records lost");
            else if (n < 0) {
                perror("read kmsg");
                return 1;
            } else if (!n || fwrite(buf, 1, n, stdout) != (size_t)n)
                return 1;
        }
        if (fflush(stdout) || ferror(stdout)) return 1;
    }
}
