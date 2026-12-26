// Single-input Astra/Hotbird field test. No external network or recording.
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct mux {
    const char *name;
    int freq, sr, fec, s2, tid;
    char pol;
};
static const struct mux muxes[][2] = {
    {{"Astra-HL",11493,22000,23,1,1019,'h'}, {"Hotbird-HL",11258,27500,34,1,300,'h'}},
    {{"Astra-VL",11347,22000,23,1,1010,'v'}, {"Hotbird-VL",10992,27500,23,0,12400,'v'}},
    {{"Astra-VH",12480,27500,34,0,33,'v'}, {"Hotbird-VH",12558,27500,56,1,9200,'v'}},
    {{"Astra-HH",12188,27500,34,0,1089,'h'}, {"Hotbird-HH",11900,27500,34,1,5900,'h'}}
};

static int64_t ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

struct pat {
    unsigned char data[1024];
    int used, cc;
};

// Assemble the first PAT section, including across multiple TS packets.
static int packet(struct pat *pat, const unsigned char *p)
{
    if (p[0] != 0x47 || (p[1] & 0x9f) || p[2] || (p[3] & 0xc0) || !(p[3] & 16))
        return -1;
    int off = 4 + ((p[3] & 32) ? 1 + p[4] : 0);
    int cc = p[3] & 15;
    if (p[1] & 64) {
        pat->used = 0;
        if (off >= 188) return -1;
        off += 1 + p[off];
    } else if (!pat->used || cc != ((pat->cc + 1) & 15)) {
        return -1;
    }
    if (off >= 188) return -1;
    pat->cc = cc;
    int n = 188 - off;
    if (n > 1024 - pat->used) n = 1024 - pat->used;
    unsigned char *s = pat->data;
    memcpy(s + pat->used, p + off, n);
    pat->used += n;
    if (pat->used < 3) return -1;
    int size = 3 + ((s[1] & 15) << 8) + s[2];
    if (size > pat->used) return -1;
    pat->used = 0;
    if (size < 12 || s[0] || !(s[1] & 128) || !(s[5] & 1)) return -1;
    uint32_t crc = 0xffffffff;
    for (int i = 0; i < size; i++) {
        crc ^= (uint32_t)s[i] << 24;
        for (int j = 0; j < 8; j++)
            crc = (crc << 1) ^ ((crc >> 31) ? 0x04c11db7u : 0);
    }
    return crc ? -1 : (s[3] << 8) + s[4];
}

static int stream(int fd, const struct mux *m, int src, int64_t deadline, int hold)
{
    struct sockaddr_in addr = {.sin_family=AF_INET, .sin_port=htons(8080),
                               .sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr))) {
        perror("connect");
        return 0;
    }
    char req[384];
    int len = snprintf(req, sizeof(req),
        "GET /?src=%d&fe=1&freq=%d&pol=%c&msys=%s&sr=%d&fec=%d&pids=0,16,17,18 HTTP/1.0\r\n"
        "Host: 127.0.0.1:8080\r\nConnection: close\r\n\r\n", src, m->freq, m->pol,
        m->s2 ? "dvbs2&mtype=8psk" : "dvbs&mtype=qpsk", m->sr, m->fec);
    if (send(fd, req, len, MSG_NOSIGNAL) != len) return 0;
    unsigned char buf[8192];
    int used = 0, headers = 1, hits = 0, last = -1;
    int64_t first = 0;
    struct pat pat = {0};
    struct pollfd pollfd = {.fd=fd, .events=POLLIN};
    for (;;) {
        int left = deadline - ms();
        if (left <= 0 || poll(&pollfd, 1, left) <= 0) break;
        int n = read(fd, buf + used, sizeof(buf) - 1 - used);
        if (n <= 0) break;
        used += n;
        int pos = 0;
        if (headers) {
            buf[used] = 0;
            char *end = strstr((char *)buf, "\r\n\r\n");
            if (!end) continue;
            if (used < 12 || memcmp(buf + 9, "200", 3)) {
                printf("HTTP %.12s ", buf);
                break;
            }
            pos = end - (char *)buf + 4;
            headers = 0;
        }
        while (used - pos >= 188) {
            int tid = packet(&pat, buf + pos);
            pos += 188;
            if (tid < 0) continue;
            if (tid != last) printf("observed=%d ", tid);
            last = tid;
            hits = tid == m->tid ? hits + 1 : 0;
            if (hits == 3) {
                first = ms();
                printf("PAT=%lldms ", (long long)(first - deadline + 7000));
                deadline = first + hold + 2000;
            }
            if (first && !hits) return 0;
            if (hits >= 3 && ms() >= first + hold) return 1;
        }
        memmove(buf, buf + pos, used - pos);
        used -= pos;
    }
    if (last == -1) printf("no-valid-PAT ");
    return 0;
}

static int tune(const struct mux *m, int src, int hold)
{
    int64_t start = ms();
    printf("src=%d %s %d%c expected=%d ", src, m->name, m->freq, m->pol, m->tid);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int ok = fd >= 0 && stream(fd, m, src, start + 7000, hold);
    FILE *sec = fopen("/proc/axe_sec", "r");
    char line[256];
    if (sec && fgets(line, sizeof(line), sec)) {
        line[strcspn(line, "\n")] = 0;
        printf("[%s] ", line);
        if (!strstr(line, " mode=direct ") || !strstr(line, " lock=1 rc=0 failed_steps=00000"))
            ok = 0;
    } else ok = 0;
    if (sec) fclose(sec);
    if (fd >= 0) close(fd);
    printf("%lldms %s\n", (long long)(ms() - start), ok ? "OK" : "MISS");
    fsync(STDOUT_FILENO);
    usleep(500000);
    return ok;
}

int main(void)
{
    setbuf(stdout, NULL);
    int64_t start = ms();
    int scores[2] = {0};
    puts("Probe A/B mapping (misses during discovery are normal)");
    for (int plane = 0; plane < 2; plane++) {
        for (int sat = 0; sat < 2; sat++)
            for (int port = 0; port < 2; port++)
                scores[sat ^ port] += tune(&muxes[plane][sat], port+1, 0);
        if (scores[0] != scores[1]) break;
    }
    int swap = scores[1] > scores[0];
    printf("Astra src=%d Hotbird src=%d%s\n", 1+swap, 2-swap,
           scores[0] == scores[1] ? " (assumed, inconclusive probe)" : "");
    int passed = 0, total = 0;
    for (int round = 0; ms() - start < 2400000; round++) {
        printf("Round %d uptime=%llds\n", round+1, (long long)((ms()-start)/1000));
        for (int plane = 0; plane < 4; plane++)
            for (int i = 0; i < 2; i++) {
                if (ms() - start >= 2400000) goto done;
                int sat = (round & 1) ^ i;
                passed += tune(&muxes[plane][sat], 1 + (sat ^ swap), 4000);
                total++;
            }
        if (round == 1 && !passed) break;
    }
done:
    int ok = total >= 16 && passed == total;
    printf("RESULT %s %d/%d\n", ok ? "PASS" : "INCOMPLETE", passed, total);
    return !ok;
}
