#!/bin/sh
set -eu
tmp=$(mktemp -d)
trap 'rm -f "$tmp/check"; rmdir "$tmp"' EXIT
{
    cat <<'CPP'
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#define LOG(...)
#define LOGM(...)
constexpr int DVB_FRAME=188, DEFAULT_LOG=1, LOG_DMX=2;
struct { int pids_all_no_dec=1, debug=0; } opts;
struct SPid { int pid, is_decrypted, dec_err; };
struct adapter {
    int id, drop_encrypted, ca_mask, rlen, dec_err, null_packets;
    uint8_t buf[256*188];
    SPid pids[3];
} a[2];
int calls[2];
SPid *find_pid(int id, int pid) {
    ++calls[id];
    for (auto &p:a[id].pids) if (p.pid==pid) return &p;
    return nullptr;
}
int PID_FROM_TS(uint8_t *b) { return b[1]*256+b[2]; }
bool get_has_pcr(uint8_t *b) { return b[4]; }
void mark_pcr_only(uint8_t *b) { b[5]=1; }
void mark_pid_null(uint8_t *b) { b[5]=2; }
void mark_padding_header(uint8_t *b) { b[5]=3; }
namespace before {
CPP
    sed -n '/^void mark_pids_null(adapter \*ad) {/,/^}/p' "$1/pmt.cpp"
    echo '}'
    sed -n '/^void mark_pids_null(adapter \*ad) {/,/^}/p' "$2/pmt.cpp"
    cat <<'CPP'
int main() {
    for(int k=0;k<48;++k) {
        a[0]={};
        a[0].rlen=sizeof a[0].buf;
        a[0].ca_mask=k%2;
        a[0].drop_encrypted=(k/2)%3;
        a[0].pids[0]={255,0,9};
        a[0].pids[1]={259,1,2};
        a[0].pids[2].pid=k%4==0?8192:0;
        for(int i=0;i<256;++i) {
            auto b=a[0].buf+i*188;
            int pid=i%17==0?8191:i%13==0?500:i%11==0?0:i%7?255:259;
            b[1]=pid>>8; b[2]=pid; b[3]=(i+k)%5?0:128; b[4]=i%2;
        }
        a[1]=a[0]; a[1].id=1;
        before::mark_pids_null(a);
        mark_pids_null(a+1);
        a[1].id=0;
        assert(!memcmp(a,a+1,sizeof a[0]));
    }
    assert(calls[1]<calls[0]);
    printf("PASS lastpid synthetic lookups %d -> %d\n",calls[0],calls[1]);
}
CPP
} | c++ -O2 -Wall -Werror -std=c++17 -x c++ -o "$tmp/check" -
"$tmp/check"
