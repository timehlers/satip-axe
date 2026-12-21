#!/bin/sh
# Host-only simulation. Intercept every signal, exec and power operation.
set -eu
cd "$(dirname "$0")/.."
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
cc -Wall -Wextra -Werror -o "$t/test" -x c - <<'EOF'
#define _GNU_SOURCE
#include <assert.h>
#include <unistd.h>
#include <sys/reboot.h>
#include <signal.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
static int term, killed, final;
static int mock_signal(pid_t p, int sig)
{
    assert(p != 1 && p != getpid() && p != getppid());
    if (p == -1) final++;
    else if (p < 0) kill(p, sig); /* Only the test worker's process group. */
    else if (sig == SIGTERM) term++;
    else if (sig == SIGKILL) killed++;
    return 0;
}
static void mock_command(const char *cmd)
{
    dprintf(1, "%s\n", cmd);
    if (strstr(cmd, "umount -a -t"))
        pause();
    _exit(1);
}
#define open(path, ...) open("lock", O_RDWR|O_CREAT, 0600)
#define access(path, mode) 0
#define chdir(path) 0
#define sleep(n) ((void)0)
#define usleep(n) usleep(10000)
#define kill mock_signal
#define daemon(a,b) 0
#define execl(path, sh, opt, cmd, end) mock_command(cmd)
#define reboot(action) do { assert(term && killed && final == 1); puts((action) == RB_HALT_SYSTEM ? "halt" : "reboot"); return 0; } while (0)
#include "tools/target/axe-power.c"
EOF
cd "$t"
sleep 15 &
helper=$!
trap 'kill "$helper" 2>/dev/null || :; rm -rf "$t"' EXIT
for action in halt reboot; do
    timeout 6 ./test "$action" >log 2>err || { cat err; exit 1; }
    grep -q 'local unmount incomplete' err
    grep -q 'NFS unmount timed out' err
    grep -q 'umount -al' log
    test "$(tail -1 log)" = "$action"
done
echo 'PASS halt and reboot continue after cleanup failures and stalled NFS'
