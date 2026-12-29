#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# One transient fault per run; count gate transitions as single operations.
set -eu
src=${1:?pass patched frontend source directory}
drv=$(dirname "$0")/../kernel/drivers
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^static int path_power(/,/^}/p' "$drv/idl4k-nim.c" > "$tmp/path.h"
sed -n '/^static u8 parked;/,/^static int park_rx(/ { /^static int park_rx(/!p; }
        /^static void direct_mute(/,/^}/p
        /^static int direct_voltage(/,/^}/p
        /^static int rx_power(.*);$/p
        /^static int direct_off(/,/^}/p
        /^static u8 plane_users(/,/^}/p
        /^static int quattro_update(/,/^}/p
        /^static int idle_closed(/,/^}/p
        /^static int sec_voltage(/,/^}/p
        /^static int sec_send(/,/^}/p
        /^static int sec_init(/,/^}/p
        /^static enum dvbfe_search sec_search(/,/^}/p
        /^static int sec_status(/,/^}/p' "$drv/idl4k-sec.h" > "$tmp/rx.h"
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -O2 -I"$tmp" -I"$src" -I"$drv" -x c -o "$tmp/probe" - <<'C'
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
#include "stv0900_reg.h"
#define ARRAY_SIZE(a) (int)(sizeof(a)/sizeof((a)[0]))
#define BIT(i) (1U<<(i))
#define module_param_named(...)
#define lockdep_assert_held(...) ((void)0)
#define mutex_lock(...) ((void)0)
#define mutex_unlock(...) ((void)0)
#define msleep(...) ((void)0)
#define pr_notice(...) ((void)0)
#define pr_warn(...) ((void)0)
#define pr_debug(...) ((void)0)
#define pr_err(...) ((void)0)
#define WRITE_ONCE(x,v) ((x)=(v))
#define memchr_inv(p,v,n) memcmp(p,(u8[4]){0},n)
enum fe_sec_voltage { SEC_VOLTAGE_13, SEC_VOLTAGE_18, SEC_VOLTAGE_OFF };
enum { SEC_TONE_OFF, SEC_TONE_ON };
static bool idle_pm=true, idle_fault, gate_fault, sec_direct, sec_quattro, sec_enabled=true;
static u8 high_band;
#define master_power(on) 0
#define powered_paths(chip) ((chip)->active)
static unsigned opened, commanded, searched, locked, stream_locks, tune_epoch[4];
static enum fe_sec_voltage volts=SEC_VOLTAGE_OFF;
static int sec_error;
static u8 direct_volts[4], requested_volts[4], requested_high, rf_pair[2];
static u32 direct_failed;
static struct { u8 demod_address; } chips[]={{0x68},{0x69}};
static struct nim_chip { void *bus; int index,addr,active; } tuners[]={
    {.index=0,.addr=0x60},{.index=1,.addr=0x63}
};
struct bank { u8 demod[65536], tuner[16]; };
static struct bank hw[2],reference[2];
static int op,fail;
static bool gate[2];
static int nim_gate(void *bus,int c,bool open)
{
    assert(!bus);
    if (++op==fail) return -EIO;
    gate[c]=open;
    return 0;
}
static int nim_read(void *bus,u8 addr,u16 reg,u8 *v)
{
    assert(!bus && (addr==0x68 || addr==0x69));
    if (++op==fail) return -EIO;
    *v=hw[addr-0x68].demod[reg];
    return 0;
}
static int sec_write(u8 addr,u16 reg,u8 *v,int len)
{
    assert((len==1 || len==2) && (addr==0x68 || addr==0x69));
    if (++op==fail) return -EIO;
    memcpy(hw[addr-0x68].demod+reg,v,len);
    return 0;
}
static u8 *treg(int addr,u8 reg)
{
    assert((addr==0x60 || addr==0x63) && reg<16 && gate[addr==0x63]);
    return &hw[addr==0x63].tuner[reg];
}
static int tuner_read(void *bus,int addr,u8 reg,u8 *v)
{
    assert(!bus);
    if (++op==fail) return -EIO;
    *v=*treg(addr,reg);
    return 0;
}
static int tuner_write(void *bus,int addr,u8 *buf,int len)
{
    assert(!bus && len==2);
    if (++op==fail) return -EIO;
    *treg(addr,buf[0])=buf[1];
    return 0;
}
#include "path.h"
#include "idl4k-idle.h"
struct dvb_frontend { int index; };
enum dvbfe_search { DVBFE_ALGO_SEARCH_FAILED, DVBFE_ALGO_SEARCH_SUCCESS };
enum fe_status { FE_HAS_LOCK=16 };
#define status_orig(fe,s) (*(s)=FE_HAS_LOCK,0)
#define sec_index(fe) ((fe)->index)
static bool plane_pm, scr_off_pending;
static int scr_master, scr_owner=-1;
struct dvb_diseqc_master_cmd { u8 msg[6], msg_len; };
static struct dvb_diseqc_master_cmd current_cmd[4];
static bool sec_jess;
static u8 slots[4]={3,0,2,1};
static int sent, send_errors, last_send_rc, last_send_adapter, burst_target;
#define direct_send(...) (-EACCES)
#define sec_burst(i,...) (burst_target=(i),0)
static struct dvb_frontend fes[4], *frontends[4];
static u8 tones;
static int tone_orig(struct dvb_frontend *fe, int on) {
    if (on) tones |= BIT(fe->index);
    else tones &= ~BIT(fe->index);
    return 0;
}
static int mock_voltage(void *s, enum fe_sec_voltage v) {
    assert(s && v<=SEC_VOLTAGE_OFF);
    return 0;
}
static struct {struct {int (*set_voltage)(void *,enum fe_sec_voltage);} ops;} supply[4];
#define init_orig(fe) tone_orig(fe, SEC_TONE_OFF)
static int sec_power(enum fe_sec_voltage v) { volts=v; return 0; }
#define axe_dvr_cut(i,e) ((void)0)
#define sec_prepare(i) 0
#define search_orig(fe) DVBFE_ALGO_SEARCH_SUCCESS
#include "rx.h"

static void reset(void)
{
    memset(snapshot,0,sizeof(snapshot));
    memset(gate,0,sizeof(gate));
    memset(saved_path,0,sizeof(saved_path));
    memset(hw,0,sizeof(hw));
    for (int c=0;c<2;c++) {
        hw[c].tuner[1]=hw[c].tuner[11]=0x30;
        hw[c].tuner[10]=0xbf;
        hw[c].demod[R0900_TSTTNR1]=hw[c].demod[R0900_TSTTNR3]=2;
    }
    idle_fault=gate_fault=asleep=false;
    parked=opened=commanded=locked=searched=stream_locks=0;
    op=fail=0;
}

static void check_scr(void)
{
    struct dvb_frontend master={0}, peer={1};
    for (int jess=0;jess<2;jess++) {
        reset();
        sec_jess=jess;
        opened=3;
        struct dvb_diseqc_master_cmd cmd={{0xe0,0x10,0x5a,0,1},5};
        if (jess) cmd=(struct dvb_diseqc_master_cmd){{0x70,0,1,0},4};
        for (int i=0;i<2;i++) {
            struct dvb_frontend *sender=i ? &peer : &master;
            struct dvb_frontend *other=i ? &master : &peer;
            assert(!sec_voltage(sender,SEC_VOLTAGE_18));
            assert(sec_voltage(other,SEC_VOLTAGE_13)==-EBUSY);
            assert(sec_send(other,&cmd)==-EACCES);
            assert(volts==SEC_VOLTAGE_18 && scr_owner==i);
            assert(!sec_send(sender,&cmd) && burst_target==1);
            assert(commanded==2 && tune_epoch[1]==(unsigned)i+1 && !tune_epoch[0]);
            assert(!sec_voltage(sender,SEC_VOLTAGE_13));
        }
        cmd.msg[jess ? 1 : 3]=jess ? 31<<3 : 7<<5;
        assert(!sec_voltage(&master,SEC_VOLTAGE_18));
        assert(sec_send(&master,&cmd)==-EINVAL && scr_owner==-1);
        assert(commanded==2 && volts==SEC_VOLTAGE_13);
        assert(!sec_voltage(&peer,SEC_VOLTAGE_18));
        assert(!idle_closed(0) && volts==SEC_VOLTAGE_18 && scr_owner==1);
        assert(!idle_closed(1) && volts==SEC_VOLTAGE_OFF && scr_owner==-1);
        tune_epoch[1]=0;
    }
    puts("PASS SCR/JESS shared and per-FE senders, slot mapping, contention and close");
}

static void check_scr_clocks(void)
{
    const int orders[][4] = {{2,3,1,0}, {0,1,2,3}};
    sec_jess=false;
    for (int master=0;master<4;master++) for (int order=0;order<2;order++) {
        reset();
        scr_master=master;
        volts=SEC_VOLTAGE_13;
        for (int n=0;n<4;n++) {
            int i=orders[order][n];
            struct dvb_frontend fe={i};
            commanded |= BIT(i);
            assert(sec_search(&fe)==DVBFE_ALGO_SEARCH_SUCCESS);
            assert(parked==(15^commanded) && stream_locks==commanded);
            for (int c=0;c<2;c++) {
                u8 *v=hw[c].demod;
                bool off=c!=master/2 && !(commanded & (3 << (2*c)));
                assert(v[R0900_SYNTCTRL]==(off ? 0x80 : 0));
                assert((v[R0900_STOPCLK1] & 0x10)==(off ? 0x10 : 0));
                assert((v[R0900_STOPCLK2] & 0x01)==(off ? 1 : 0));
                assert(v[R0900_TSTTNR1]==2 && v[R0900_TSTTNR3]==2);
                if (n==3) assert(!v[R0900_STOPCLK1] && !v[R0900_STOPCLK2]);
            }
        }
    }
    scr_master=0;
    volts=SEC_VOLTAGE_OFF;
    puts("PASS SCR101 clocks, all master inputs, orders 3421 and 1234");
}

static void check_planes(void)
{
    sec_direct=true;
    for (int i=0;i<4;i++) {
        fes[i].index=i;
        frontends[i]=&fes[i];
        supply[i].ops.set_voltage=mock_voltage;
    }
    for (int mode=0;mode<3;mode++) {
        reset();
        sec_quattro=mode!=0;
        plane_pm=mode==2;
        assert(!idle_enter() && asleep);
        for (int routes=0;routes<256;routes++) {
            for (int step=0;step<8;step++) {
                int i=(step+(routes%4))%4;
                if (step<4) {
                    int input=(routes>>(2*i))&3;
                    assert(!sec_init(frontends[i]) && !asleep);
                    requested_volts[i]=input&1 ? 13 : 18;
                    requested_high=(requested_high&~BIT(i))|(input<2 ? BIT(i) : 0);
                    if (!sec_quattro) {
                        assert(!direct_voltage(i,input&1 ? SEC_VOLTAGE_13 : SEC_VOLTAGE_18));
                        high_band |= requested_high & BIT(i);
                        tones=high_band;
                    }
                    assert(sec_search(frontends[i])==DVBFE_ALGO_SEARCH_SUCCESS);
                } else {
                    assert(!idle_closed(i));
                    assert(!idle_enter());
                }
                assert(asleep==!opened && commanded==opened && tones==high_band);
                if (opened) assert(parked==(15^opened));
                for (int p=0;p<4;p++) {
                    unsigned users=0;
                    for (int j=0;j<4;j++)
                        if ((opened&BIT(j)) && ((routes>>(2*j))&3)==p) users|=BIT(j);
                    if (sec_quattro) {
                        assert(plane_users(p)==users);
                        bool on=plane_pm ? !!users : !!opened;
                        assert(direct_volts[p]==(on ? (p&1 ? 13 : 18) : 0));
                        assert(!!(tones&BIT(p))==(on && p<2));
                    } else assert(!!direct_volts[p]==!!(opened&BIT(p)));
                }
            }
        }
    }
    puts("PASS Direct, Quattro fixed and selective: 256 assignments each");
}

int main(void)
{
    reset();
    assert(!idle_enter() && asleep);
    int enter=op;
    op=0;
    assert(!idle_leave() && !asleep);
    int wake=op;
    memcpy(reference,hw,sizeof(hw));
    int rolled=0,latched=0;
    for (int n=1;n<=enter;n++) {
        reset();
        fail=n;
        assert(idle_enter()==-EIO && !asleep);
        if (idle_fault) {
            assert(gate_fault && idle_leave()==-EIO);
            latched++;
        } else {
            assert(!memcmp(reference,hw,sizeof(hw)) && !gate[0] && !gate[1]);
            assert(!idle_enter() && asleep && !idle_leave());
            rolled++;
        }
    }
    printf("Standby entry: %d recovered, %d latched gate faults\n",rolled,latched);
    int blocked=0;
    for (int n=1;n<=wake;n++) {
        reset();
        assert(!idle_enter());
        op=0;
        fail=n;
        assert(idle_leave()==-EIO && idle_fault && !asleep);
        int before=op;
        if (idle_leave()==-EIO && op==before) blocked++;
    }
    printf("Wake: %d/%d retries blocked without another bus operation\n",blocked,wake);
    int changed=0,other=0,sibling=0,total=0;
    for (int i=0;i<4;i++) for (int sleep=0;sleep<2;sleep++) {
        reset();
        assert(!rx_power(i,true));
        int steps=op;
        for (int n=1;n<=steps;n++) {
            reset();
            if (!sleep) assert(!rx_power(i,true));
            struct bank before=hw[i/2],peer=hw[1-i/2];
            op=0;
            fail=n;
            assert(rx_power(i,sleep)==-EIO && idle_fault);
            assert(!memcmp(&peer,&hw[1-i/2],sizeof(peer)));
            u8 *v=hw[i/2].demod;
            changed+=memcmp(&before,&hw[i/2],sizeof(before))!=0;
            /* Ignore only this path's ADC, packet, sampling and Viterbi bits. */
            int p=i&1;
            u8 m1=(p ? F0900_STOP_CLKPKDT2 | F0900_STOP_CLKADCI2 :
                       F0900_STOP_CLKPKDT1 | F0900_STOP_CLKADCI1) & 255;
            u8 m2=(p ? F0900_STOP_CLKSAMP2 | F0900_STOP_CLKVIT2 :
                       F0900_STOP_CLKSAMP1 | F0900_STOP_CLKVIT1) & 255;
            assert(!((v[R0900_STOPCLK1]^before.demod[R0900_STOPCLK1]) & ~m1));
            assert(!((v[R0900_STOPCLK2]^before.demod[R0900_STOPCLK2]) & ~m2));
            int adc=p ? R0900_TSTTNR1 : R0900_TSTTNR3;
            assert(v[adc]==before.demod[adc]);
            for (int j=1;j<=2;j++) {
                unsigned active=15^BIT(i);
                commanded=locked=searched=stream_locks=active;
                struct dvb_frontend fe={i^j};
                enum fe_status status=0;
                assert(!sec_status(&fe,&status) && status==FE_HAS_LOCK);
                assert(stream_locks==active);
                int lost=sec_search(&fe)==DVBFE_ALGO_SEARCH_FAILED;
                if (j==1) sibling+=lost;
                else other+=lost;
                assert(stream_locks==(lost ? active^BIT(fe.index) : active));
            }
            total++;
        }
    }
    printf("Path park/wake: %d/%d changed registers; blocked sibling %d/%d, other chip %d/%d\n",
           changed,total,sibling,total,other,total);
    check_scr();
    check_scr_clocks();
    check_planes();
    return sibling!=total || other!=total;
}
C
"$tmp/probe"
