#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include "rt-batch.h"

void axe_host_decrypt(const struct dvbcsa_bs_key_s *,
                      const struct dvbcsa_bs_batch_s *, unsigned);
#ifdef MOCK
#include <errno.h>
static unsigned jobs, fault, opens;
static int fake_open(const char *path, int flags, ...)
{
    if (!opens++) { errno = ENOENT; return -1; }
    return strcmp(path, "/proc/" AXE_BATCH_NODE) ? -1 : 42;
}
static int fake_ioctl(int fd, unsigned long request, struct axe_batch *b)
{
    if (fd != 42 || request != AXE_CALL) return -1;
    struct dvbcsa_bs_batch_s p[33] = {0};
    unsigned n = 0;
    for (unsigned i=0; i<32; i++)
        if (b->len[i]) p[n++] = (struct dvbcsa_bs_batch_s){b->data[i], b->len[i]};
    axe_host_decrypt(&b->key, p, 184);
    jobs++;
    if (fault) { errno = fault; return -1; }
    return 0;
}
#include <fcntl.h>
#include <unistd.h>
#define open fake_open
#define ioctl fake_ioctl
#define close(x) ((void)(x))
#include "lib-route.c"
#endif

static int compare_batches(int argc, char **argv)
{
    unsigned rounds = 256;
#ifndef MOCK
    extern _Thread_local unsigned axe_rt_done;
    if (argc == 2 && !strcmp(argv[1], "demand"))
        rounds = 2048;
    if (argc == 2 && !strcmp(argv[1], "wait")) {
        for (int i=0;;i++) {
            FILE *f=fopen("/sys/module/axe_rt/parameters/batch_ready","r");
            if (!f) return 4;
            int ready=fgetc(f);
            fclose(f);
            if (ready=='Y') break;
            if (i>=150) return 5;
            usleep(10000);
        }
    }
    unsigned baseline=axe_rt_done;
#endif
    struct dvbcsa_bs_batch_s x[33] = {0}, y[33] = {0};
    unsigned char a[32][186], b[32][186];
    struct dvbcsa_bs_key_s *k = dvbcsa_bs_key_alloc();
    if (!k || dvbcsa_bs_batch_size()!=32) return 1;
    for (unsigned j=0; j<rounds; j++) {
        unsigned char cw[8];
        for (unsigned i=0;i<8;i++) cw[i]=j+17*i;
        dvbcsa_bs_key_set(cw,k);
        unsigned n=1+j%32;
        for (unsigned i=0;i<n;i++) {
            unsigned len=i%2 ? 184 : 1+(j+i*3)%184;
            x[i].data=a[i]+1; y[i].data=b[i]+1;
            x[i].len=y[i].len=len;
        }
        x[n].data=y[n].data=NULL;
        for (unsigned i=0;i<sizeof(a);i++) ((unsigned char *)a)[i]=j+i*19;
        memcpy(b,a,sizeof(a));
#ifdef MOCK
        if (j == 1) retry_ms = 0;
        fault = j == 254 ? EBUSY : j == 255 ? EPIPE : 0;
        if (n > 1 && j % 3 == 0) x[0].len = y[0].len = 0;
#endif
        dvbcsa_bs_decrypt(k,x,184);
        axe_host_decrypt(k,y,184);
        if (memcmp(a,b,sizeof(a))) return 2;
    }
#ifdef MOCK
    if (opens!=2 || jobs!=255 || fd!=-1 || axe_rt_done!=253) return 3;
#endif
    dvbcsa_bs_key_free(k);
#ifndef MOCK
    if (rounds == 2048) {
        unsigned offloaded=axe_rt_done-baseline;
        printf("Verified %u batches: RT=%u HOST=%u\n", rounds, offloaded, rounds-offloaded);
        if (!offloaded) { puts("FAIL: no RT replies"); return 6; }
    }
#endif
    printf("PASS %u comparisons including packet guards\n", rounds);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1],"repeat"))
        return compare_batches(argc,argv);
    char *args[]={argv[0],"demand",NULL};
    for (unsigned run=1; run<=4; run++) {
        int rc=compare_batches(2,args);
        if (rc) return rc;
        printf("Session %u/4 verified\n",run);
        if (run<4) sleep(5);
    }
    return 0;
}
