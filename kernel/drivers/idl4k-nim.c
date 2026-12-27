// SPDX-License-Identifier: GPL-2.0
/* IDL4K quad DVB frontend, satellite equipment control and TS transport. */
#include <linux/module.h>
#include <linux/vmalloc.h>
#include <linux/kthread.h>
#include <linux/proc_fs.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/platform_device.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/irqdomain.h>
#include <linux/seq_file.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/i2c.h>
#include <media/dvbdev.h>
#include <media/dmxdev.h>
#include <media/dvb_demux.h>
#include <linux/math64.h>
#include "axe-stv6120-pll.h"
#include "stv0900.h"
#include "stv0900_reg.h"
#include "stv0900_priv.h"

static struct stv0900_reg dual_ts[] = {
	{ R0900_OUTCFG, 0x4a },
	{ R0900_TSGENERAL, 0x00 },
	{ R0900_TSGENERAL1X, 0x00 },
	{ R0900_P1_TSCFGH, 0xd0 },
	{ R0900_P1_TSCFGM, 0x00 },
	{ R0900_P1_TSCFGL, 0x20 },
	{ R0900_P2_TSCFGH, 0xd0 },
	{ R0900_P2_TSCFGM, 0x00 },
	{ R0900_P2_TSCFGL, 0x20 },
	{ 0xffff, 0 },
};

static struct stv0900_config chips[2];
static struct dvb_adapter adapters[4];
static struct dvb_frontend *frontends[4];
static short numbers[DVB_MAX_ADAPTERS] = {
	[0 ... DVB_MAX_ADAPTERS - 1] = DVB_UNSET
};

static int nim_read(struct i2c_adapter *bus, u8 addr, u16 reg, u8 *val)
{
	u8 pointer[] = { reg >> 8, reg & 0xff };
	struct i2c_msg msgs[] = {
		{ .addr = addr, .buf = pointer, .len = 2 },
		{ .addr = addr, .buf = val, .len = 1, .flags = I2C_M_RD },
	};
	int ret = i2c_transfer(bus, msgs, ARRAY_SIZE(msgs));

	return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
}

static int nim_check(struct i2c_adapter *bus, u8 addr)
{
	static const u16 regs[] = {
		R0900_MID, R0900_NCOARSE, R0900_SYNTCTRL, R0900_GENCFG
	};
	u8 v[ARRAY_SIZE(regs)];
	unsigned int i, mclk;
	int ret;

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = nim_read(bus, addr, regs[i], &v[i]);
		if (ret)
			return ret;
	}
	mclk = (v[1] + 1) * 30000000U / ((v[2] & 0x20) ? 4 : 6);
	pr_notice("AXE DVB addr=%02x MID=%02x NCOARSE=%02x SYNTCTRL=%02x GENCFG=%02x MCLK=%u\n",
		  addr, v[0], v[1], v[2], v[3], mclk);
	if (v[0] != 0x30 || v[2] != 0x22 || v[3] != 0x1d || mclk != 135000000)
		return -EIO;
	return 0;
}

/* The 6.12 gate callback always returns zero. Check the actual bit. */
static int nim_gate(struct i2c_adapter *bus, int chip, bool open)
{
	struct dvb_frontend *fe = frontends[chip * 2];
	u8 addr = chips[chip].demod_address, gate;
	int ret;

	ret = fe->ops.i2c_gate_ctrl(fe, open);
	if (ret)
		return ret;
	ret = nim_read(bus, addr, R0900_P1_I2CRPT, &gate);
	if (ret)
		return ret;
	pr_notice("AXE P1 addr=%02x %s I2CRPT=%02x\n",
		  addr, open ? "open" : "close", gate);
	return !!(gate & (F0900_P1_I2CT_ON & 0xff)) == open ? 0 : -EIO;
}

static int tuner_write(struct i2c_adapter *bus, u8 addr, u8 *buf, u16 len)
{
	struct i2c_msg msg = { .addr = addr, .buf = buf, .len = len };
	int ret = i2c_transfer(bus, &msg, 1);

	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

static int tuner_read(struct i2c_adapter *bus, u8 addr, u8 reg, u8 *val)
{
	struct i2c_msg msgs[] = {
		{ .addr = addr, .buf = &reg, .len = 1 },
		{ .addr = addr, .buf = val, .len = 1, .flags = I2C_M_RD },
	};
	int ret = i2c_transfer(bus, msgs, ARRAY_SIZE(msgs));

	return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
}

struct nim_chip {
	struct i2c_adapter *bus;
	int index;
	u8 addr, saved, master, old_route;
	bool restore_route;
	bool powered, ready, direct, quattro;
	u32 khz[2], bw[2];
	int error[2];
	int (*sleep)(struct dvb_frontend *);
	u32 active, verified[2], requested[2], verified_bw[2];
	u32 peers[2], failures[2];
	int restore;
};

static struct nim_chip tuners[2];
/* Both P1 gates share SSC1. Never leave them open concurrently. */
static DEFINE_MUTEX(nim_lock);
static DEFINE_MUTEX(sec_lock);
static bool idle_pm = true;
module_param(idle_pm, bool, 0444);
MODULE_PARM_DESC(idle_pm, "Experimental IDL4K idle standby");
static unsigned int opened;
module_param_named(open_mask, opened, uint, 0444);
static int idle_enter(void);
static int idle_leave(void);
static int idle_closed(int i);
static bool idle_fault;
static bool gate_fault;
static bool sec_direct, sec_quattro;
static u8 scr_master;
static unsigned int bamp_db = 16;
module_param(bamp_db, uint, 0444);
MODULE_PARM_DESC(bamp_db, "STV6120 baseband gain in dB (0..16, even)");
static u8 rf_pair[2];

/* Both SCR paths share the configured RF input, regardless of tune order. */
static void scr_route(u8 *selectors, u8 *power)
{
	if (!sec_direct) {
		*selectors = (scr_master << 2) | scr_master;
		*power = (*power & 0xc3) | BIT(2 + scr_master);
	}
}

/* STV6120 channel 1 is P1, channel 0 is P2. Both selectors share
 * register 9, so program the complete, fixed pair under nim_lock.
 */
static int tuner_route(struct nim_chip *chip)
{
	/* STV6120: P1 selects RF in bits 3:2, P2 in bits 1:0.
	 * Direct keeps the board's initial pairs (0,1) and (2,3). */
	u8 inputs = chip->index ? (sec_direct ? 0x0b : 0) : 1;
	u8 route[] = { 9, inputs,
		       chip->index ? (sec_direct ? 0x33 : chip->saved | 0x37) : 0x0f };
	u8 check;
	int ret;

	scr_route(&route[1], &route[2]);
	if (sec_quattro) {
		route[1] = rf_pair[chip->index];
		route[2] |= BIT(2 + (route[1] >> 2)) | BIT(2 + (route[1] & 3));
		/* Do not rewrite a live sibling's matrix during BW updates. */
		if (chip->quattro && chip->direct) {
			ret = tuner_read(chip->bus, chip->addr, 9, &check);
			if (ret)
				return ret;
			if (check == route[1]) {
				ret = tuner_read(chip->bus, chip->addr, 10, &check);
				if (ret || check == route[2])
					return ret;
			}
		}
	}
	ret = tuner_write(chip->bus, chip->addr, route, sizeof(route));
	if (!ret)
		ret = tuner_read(chip->bus, chip->addr, 9, &check);
	if (!ret && check != route[1])
		ret = -EIO;
	if (!ret && (sec_quattro || !sec_direct)) {
		ret = tuner_read(chip->bus, chip->addr, 10, &check);
		if (!ret && check != route[2])
			ret = -EIO;
	}
	if (!ret) {
		chip->direct = sec_direct;
		chip->quattro = sec_quattro;
		chip->master = scr_master;
	}
	return ret;
}

static int tuner_start(struct nim_chip *chip)
{
	struct i2c_adapter *bus = chip->bus;
	u8 addr = chip->addr;
	bool second = addr == 0x63;
	u8 board[] = { 0, second ? 0x76 : 0x74, 0x50 | (bamp_db / 2) };
	u8 matrix[] = { 9, 1, 0x0c, 0x50 | (bamp_db / 2) };
	u8 init[] = { 0x15, 0x8c, 0, 0, 0x8c };
	u8 power[] = { 0x0a, 0 };
	int ret;

	ret = tuner_read(bus, addr, 0x0a, &chip->saved);
	if (ret)
		return ret;
	if (!sec_direct) {
		ret = tuner_read(bus, addr, 9, &chip->old_route);
		if (ret)
			return ret;
		chip->restore_route = true;
	}
	chip->powered = true;
	ret = tuner_write(bus, addr, board, second && !sec_direct ? 2 : sizeof(board));
	if (second) {
		matrix[1] = sec_direct ? 0x0b : 0;
		matrix[2] = sec_direct ? 0x30 : (chip->saved & 0xc0) | 0x37;
	}
	scr_route(&matrix[1], &matrix[2]);
	power[1] = matrix[2] | 3;
	if (!ret)
		ret = tuner_write(bus, addr, matrix, second && !sec_direct ? 3 : sizeof(matrix));
	if (!ret && (!second || sec_direct))
		ret = tuner_write(bus, addr, init, sizeof(init));
	if (!ret && !second && !sec_direct)
		ret = tuner_write(bus, addr, power, sizeof(power));
	chip->direct = false;
	chip->quattro = false;
	chip->master = scr_master;
	if (!ret && !sec_direct) {
		u8 route, mask;

		ret = tuner_read(bus, addr, 9, &route);
		if (!ret)
			ret = tuner_read(bus, addr, 10, &mask);
		if (!ret && (route != matrix[1] || mask != power[1]))
			ret = -EIO;
	}
	if (!ret && sec_direct)
		ret = tuner_route(chip);
	return ret;
}

/* Sample only after a failed lock check; never turn a late lock into success. */
static int pll_miss(struct nim_chip *chip, int path, u32 khz, bool peer,
		    u8 first, u8 last, int polls)
{
	int i, rc;
	u8 sample[3] = {};
	u8 reg = (path ^ peer) ? 8 : 0x12;

	for (i = 0; i < ARRAY_SIZE(sample); i++) {
		msleep(5);
		rc = tuner_read(chip->bus, chip->addr, reg, &sample[i]);
		if (rc)
			break;
	}
	pr_warn("AXE PLL miss addr=%02x P%d kHz=%u peer_kHz=%u check=%s reg=%02x polls=%d first=%02x last=%02x extra=%d samples=%02x/%02x/%02x read_rc=%d\n",
		chip->addr, path + 1, khz, chip->khz[path ^ 1],
		peer ? "peer" : "self", reg, polls, first, last, i,
		sample[0], sample[1], sample[2], rc);
	return -ENOLCK;
}

/* P2 is live: verify pair power and preserve the P1 control high bit.
 * Never toggle the shared enable register on this transition. */
static int p1_burst(struct nim_chip *chip, u8 *bank)
{
	u8 power, ctrl;
	int ret = tuner_read(chip->bus, chip->addr, 10, &power);

	if (!ret)
		ret = tuner_read(chip->bus, chip->addr, 11, &ctrl);
	if (ret || (power & 3) != 3)
		return ret ?: -EIO;
	bank[1] |= ctrl & 0x80;
	return tuner_write(chip->bus, chip->addr, bank, 9);
}

static int tuner_program(struct nim_chip *chip, int path, u32 khz, u32 hz, bool burst)
{
	struct i2c_adapter *bus = chip->bus;
	u8 addr = chip->addr;
	u8 bank[9] = { path ? 0x01 : 0x0b, 0x30 | (bamp_db / 2) };
	u8 status, value, first = 0;
	bool retried = false;
	bool reused = false;
	int ret, i;

	ret = axe_if_pll(bank + 2, khz, hz);
	if (ret)
		return ret;
	/* Blind search can request the same IF long after initial lock. */
	if (chip->khz[path] == khz && chip->bw[path] == hz) {
		ret = tuner_read(bus, addr, path ? 8 : 0x12, &status);
		if (ret)
			return ret;
		if ((status & 7) == 1) {
			reused = true;
			goto verify;
		}
		pr_notice("AXE PLL relock addr=%02x P%d kHz=%u status=%02x\n",
			  addr, path + 1, khz, status);
	}
program:
	ret = burst ? p1_burst(chip, bank) : tuner_write(bus, addr, bank, sizeof(bank));
	if (ret)
		return ret;
	for (i = 0; i < 20; i++) {
		msleep(5);
		ret = tuner_read(bus, addr, path ? 8 : 0x12, &status);
		if (ret)
			return ret;
		if (!i)
			first = status;
		if ((status & 7) == 1)
			break;
	}
	/* Retrigger only our bank, once. Never reset shared power or the peer. */
	if (i == 20 && !retried) {
		pr_notice("AXE PLL retry addr=%02x P%d kHz=%u bw=%u first=%02x last=%02x\n",
			  addr, path + 1, khz, hz, first, status);
		retried = true;
		msleep(10);
		goto program;
	}
	if (i == 20)
		return pll_miss(chip, path, khz, false, first, status, i);
verify:
	/* Read N, fraction and filter back; exclude volatile calibration. */
	for (i = 0; i < 5; i++) {
		ret = tuner_read(bus, addr, bank[0] + 1 + i, &value);
		if (ret)
			return ret;
		if (value != bank[2 + i]) {
			pr_warn("AXE PLL %02x reg=%02x expected=%02x got=%02x\n",
				addr, bank[0] + 1 + i, bank[2 + i], value);
			return -EIO;
		}
	}
	if (chip->khz[path ^ 1]) {
		ret = tuner_read(bus, addr, path ? 0x12 : 8, &status);
		if (ret)
			return ret;
		if ((status & 7) != 1) {
			ret = pll_miss(chip, path, khz, true, status, status, 1);
			chip->khz[path ^ 1] = 0;
			return ret;
		}
		chip->peers[path]++;
	}
	if (reused)
		pr_notice("AXE PLL reuse addr=%02x P%d kHz=%u bw=%u\n",
			  addr, path + 1, khz, hz);
	if (retried)
		pr_notice("AXE PLL recovered addr=%02x P%d kHz=%u bw=%u\n",
			  addr, path + 1, khz, hz);
	return 0;
}

static int tuner_restore(struct nim_chip *chip)
{
	u8 saved[] = { 0x0a, chip->saved }, check;
	int ret = tuner_write(chip->bus, chip->addr, saved, sizeof(saved));

	if (!ret)
		ret = tuner_read(chip->bus, chip->addr, 0x0a, &check);
	if (!ret && check != chip->saved)
		ret = -EIO;
	if (chip->restore_route) {
		u8 route[] = { 9, chip->old_route };
		int rc = tuner_write(chip->bus, chip->addr, route, sizeof(route));

		if (!rc)
			rc = tuner_read(chip->bus, chip->addr, 9, &check);
		if (!rc && check != chip->old_route)
			rc = -EIO;
		ret = ret ?: rc;
		chip->restore_route = false;
	}
	chip->powered = false;
	chip->khz[0] = chip->khz[1] = 0;
	return ret;
}

/* Gate already open. P1 uses bank 0x0b and enable bit 1. Do not
 * change RF selectors or RF supply bits when a peer may depend on them. */
static int path_power(struct nim_chip *chip)
{
	unsigned int paths = chip->active;
	u8 power, check, buf[2];
	int ret = tuner_read(chip->bus, chip->addr, 10, &power);

	if (ret)
		return ret;
	buf[0] = 10;
	/* Changing either enable can interrupt the sibling's transport. */
	buf[1] = paths ? power | 3 : (power & 0xc0) | (chip->index ? 0x30 : 0x0c);
	if (power != buf[1]) {
		ret = tuner_write(chip->bus, chip->addr, buf, 2);
		if (!ret)
			ret = tuner_read(chip->bus, chip->addr, 10, &check);
		if (ret || check != buf[1])
			return ret ?: -EIO;
	}
	for (int p = 0; p < 2; p++) {
		if (paths & BIT(p))
			continue;
		buf[0] = p ? 1 : 11;
		ret = tuner_read(chip->bus, chip->addr, buf[0], &check);
		if (ret)
			return ret;
		buf[1] = (check & ~0x60) | 0x40;
		if (check == buf[1])
			continue;
		ret = tuner_write(chip->bus, chip->addr, buf, 2);
		if (!ret)
			ret = tuner_read(chip->bus, chip->addr, buf[0], &check);
		if (ret || check != buf[1])
			return ret ?: -EIO;
	}
	return 0;
}

static int tuner_access(struct nim_chip *chip, int path, u32 khz, u32 hz)
{
	int ret, close;

	lockdep_assert_held(&nim_lock);
	if (gate_fault || !chip->ready)
		return -ENODEV;
	ret = nim_gate(chip->bus, chip->index, true);
	if (!ret && !khz && idle_pm && chip->active)
		ret = path_power(chip);
	else if (!ret && !khz) {
		ret = tuner_restore(chip);
		if (!ret && idle_pm)
			ret = path_power(chip);
	} else if (!ret) {
		bool burst = idle_pm && !sec_direct && !path && chip->powered && !chip->khz[path] &&
			     (chip->active & BIT(1));

		if (!chip->powered) {
			ret = tuner_start(chip);
			if (ret && chip->powered)
				tuner_restore(chip);
		}
		if (!ret && (chip->direct != sec_direct || sec_quattro || chip->quattro ||
			     chip->master != scr_master))
			ret = tuner_route(chip);
		if (!ret && idle_pm && !burst)
			ret = path_power(chip);
		if (!ret)
			ret = tuner_program(chip, path, khz, hz, burst);
	}
	close = nim_gate(chip->bus, chip->index, false);
	if (close)
		gate_fault = true;
	return ret ?: close;
}

static int nim_set(struct dvb_frontend *fe, u32 value, bool bandwidth)
{
	struct nim_chip *chip = fe->tuner_priv;
	int p = fe != frontends[2 * chip->index];
	u32 khz, hz;
	int ret;

	mutex_lock(&nim_lock);
	khz = bandwidth ? chip->khz[p] : value;
	hz = bandwidth ? value : (chip->bw[p] ?: 30000000);
	if (bandwidth && !khz && chip->error[p])
		ret = chip->error[p];
	else if (!hz || khz < 950000 || khz > 2150000)
		ret = -EINVAL;
	else if (bandwidth && chip->khz[p] == khz && chip->bw[p] == hz)
		ret = 0;
	else {
		chip->active |= BIT(p);
		chip->restore = -EINPROGRESS;
		ret = tuner_access(chip, p, khz, hz);
	}
	/* Blind search may try offsets later. Record the original IF only
	 * after both STV0900 tuner callbacks have completed successfully.
	 */
	if (!ret && bandwidth && khz == fe->dtv_property_cache.frequency) {
		chip->verified[p]++;
		chip->requested[p] = khz;
		chip->verified_bw[p] = hz;
		pr_notice("AXE DTV verified addr=%02x P%d kHz=%u bw=%u\n",
			  chip->addr, p + 1, khz, hz);
	}
	if (ret) {
		chip->failures[p]++;
		pr_warn("AXE DTV addr=%02x P%d kHz=%u bw=%u rc=%d op=%s\n",
			chip->addr, p + 1, khz, hz, ret,
			!bandwidth ? "freq" : (!khz && chip->error[p] ?
			"bw-propagated" : "bw"));
	}
	chip->error[p] = ret;
	chip->khz[p] = ret ? 0 : khz;
	if (!ret)
		chip->bw[p] = hz;
	mutex_unlock(&nim_lock);
	return ret;
}

static int nim_frequency(struct dvb_frontend *fe, u32 khz)
{
	return nim_set(fe, khz, false);
}

static int nim_bandwidth(struct dvb_frontend *fe, u32 hz)
{
	return nim_set(fe, hz, true);
}

static int nim_get_frequency(struct dvb_frontend *fe, u32 *khz)
{
	struct nim_chip *chip = fe->tuner_priv;
	int p = fe != frontends[2 * chip->index];

	mutex_lock(&nim_lock);
	*khz = chip->khz[p];
	mutex_unlock(&nim_lock);
	return *khz ? 0 : -ENODATA;
}

/* Restore via the frontend sleep hook: DVB core would open a per-path
 * gate around tuner_ops.sleep, but both AXE paths use P1 exclusively.
 */
static int nim_sleep(struct dvb_frontend *fe)
{
	struct nim_chip *chip = fe->tuner_priv;
	int p = fe != frontends[2 * chip->index];
	int ret = 0;

	mutex_lock(&sec_lock);
	mutex_lock(&nim_lock);
	chip->active &= ~BIT(p);
	chip->khz[p] = 0;
	chip->bw[p] = 0;
	if ((!chip->active || idle_pm) && chip->powered) {
		chip->restore = tuner_access(chip, p, 0, 0);
		pr_notice("AXE DTV sleep addr=%02x restore_rc=%d\n",
			  chip->addr, chip->restore);
		ret = chip->restore;
	}
	mutex_unlock(&nim_lock);
	if (chip->sleep)
		ret = chip->sleep(fe) ?: ret;
	ret = idle_closed(2 * chip->index + p) ?: ret;
	if (!ret && idle_pm)
		ret = idle_enter();
	mutex_unlock(&sec_lock);
	return ret;
}

static int nim_show(struct seq_file *m, void *unused)
{
	int i;

	mutex_lock(&nim_lock);
	for (i = 0; i < ARRAY_SIZE(frontends); i++) {
		struct nim_chip *chip = &tuners[i / 2];
		int p = i & 1;

		seq_printf(m, "%d %u %u %u %u %d %d %u %u\n", i, chip->verified[p],
			   chip->requested[p], chip->verified_bw[p], chip->active,
			   chip->error[p], chip->restore, chip->peers[p],
			   chip->failures[p]);
	}
	mutex_unlock(&nim_lock);
	return 0;
}

static int nim_check_tuner(struct nim_chip *chip)
{
	int ret = -ENODEV, n = chip->index;
	u8 v0 = 0, v1 = 0;
	bool cold, warm;

	mutex_lock(&nim_lock);
	if (gate_fault || !frontends[2 * n]->ops.i2c_gate_ctrl)
		goto out;
	ret = nim_gate(chip->bus, n, true);
	if (!ret)
		ret = tuner_read(chip->bus, chip->addr, 0, &v0);
	if (!ret)
		ret = tuner_read(chip->bus, chip->addr, 1, &v1);
	if (nim_gate(chip->bus, n, false))
		gate_fault = true;
	/* Sleep restores power (0x0a), not the board or path-1 settings.
	 * The preceding module may have used a different gain (low nibble).
	 */
	/* Before the first tune, path_power() can park the reset bank
	 * (0x33 -> 0x53) without programming the board register.
	 */
	cold = v0 == 0x77 && (v1 == 0x33 || v1 == 0x53);
	warm = v0 == (n ? 0x76 : 0x74) &&
	       ((v1 & 0x0f) <= 8 && ((v1 & 0xf0) == 0x50 || (v1 & 0xf0) == 0x30));
	if (gate_fault || ret || !(cold || warm)) {
		ret = ret ?: (gate_fault ? -EIO : -ENODEV);
		goto out;
	}
	chip->ready = true;
out:
	pr_notice("AXE STV6120 addr=%02x regs=%02x/%02x gate_fault=%d ready=%d rc=%d\n",
		  chip->addr, v0, v1, gate_fault, chip->ready, ret);
	mutex_unlock(&nim_lock);
	return ret;
}

enum { PID_SLOTS = 64, PID_UNUSED = 0xe000 };

static struct axe_dmx {
	struct file_operations ops;
	const struct file_operations *core;
	struct mutex reading;
	atomic_t dvr_overflows, dvr_error_bytes;
	bool reader;
	struct dvb_demux demux;
	struct dmxdev dev;
	struct dmx_frontend rf, memory;
	int (*inject)(struct dmx_demux *, const char __user *, size_t);
	bool memory_feed[PID_SLOTS];
} streams[4];

#include "quad-dvr.h"

static int live_feed(struct dvb_demux_feed *feed, bool start);
static const struct proc_ops service_ops;
static DEFINE_MUTEX(pid_lock);
static bool transport_reserved;
static unsigned int memory_users;

/* dmxdev switches to DMX_MEMORY_FE for a DVR writer. A filter may
 * outlive that descriptor, and a write can be in flight without filters.
 */
static int memory_get(void)
{
	int ret = 0;

	mutex_lock(&pid_lock);
	if (transport_reserved)
		ret = -EBUSY;
	else
		memory_users++;
	mutex_unlock(&pid_lock);
	return ret;
}

static void memory_put(void)
{
	mutex_lock(&pid_lock);
	memory_users--;
	mutex_unlock(&pid_lock);
}

static int memory_write(struct dmx_demux *d, const char __user *buf, size_t count)
{
	struct axe_dmx *s = container_of(d, struct axe_dmx, demux.dmx);
	int ret = memory_get();

	if (ret)
		return ret;
	ret = s->inject(d, buf, count);
	memory_put();
	return ret;
}

static int start_feed(struct dvb_demux_feed *feed)
{
	struct axe_dmx *s = container_of(feed->demux, struct axe_dmx, demux);

	if (s->demux.dmx.frontend == &s->memory) {
		int ret = memory_get();

		if (!ret)
			s->memory_feed[feed->index] = true;
		return ret;
	}
	return live_feed(feed, true);
}

static int stop_feed(struct dvb_demux_feed *feed)
{
	struct axe_dmx *s = container_of(feed->demux, struct axe_dmx, demux);

	if (s->memory_feed[feed->index]) {
		s->memory_feed[feed->index] = false;
		memory_put();
		return 0;
	}
	return live_feed(feed, false);
}

static void stream_remove(int i)
{
	struct axe_dmx *s = &streams[i];
	struct dmx_demux *d = &s->demux.dmx;

	dvb_dmxdev_release(&s->dev);
	d->disconnect_frontend(d);
	d->remove_frontend(d, &s->rf);
	d->remove_frontend(d, &s->memory);
	dvb_dmx_release(&s->demux);
}

static int stream_add(int i)
{
	struct axe_dmx *s = &streams[i];
	struct dmx_demux *d = &s->demux.dmx;
	int ret;

	d->capabilities = DMX_TS_FILTERING | DMX_SECTION_FILTERING |
			  DMX_MEMORY_BASED_FILTERING;
	s->demux.filternum = PID_SLOTS;
	s->demux.feednum = PID_SLOTS;
	s->demux.start_feed = start_feed;
	s->demux.stop_feed = stop_feed;
	ret = dvb_dmx_init(&s->demux);
	if (ret)
		return ret;
	s->memory.source = DMX_MEMORY_FE;
	ret = d->add_frontend(d, &s->memory);
	if (ret)
		goto release;
	s->inject = d->write;
	d->write = memory_write;
	s->rf.source = DMX_FRONTEND_0;
	ret = d->add_frontend(d, &s->rf);
	if (ret)
		goto remove;
	ret = d->connect_frontend(d, &s->rf);
	if (ret)
		goto remove_rf;
	s->dev.filternum = s->demux.filternum;
	s->dev.demux = d;
	ret = dvb_dmxdev_init(&s->dev, &adapters[i]);
	if (!ret) {
		axe_dvr_install(s);
		return 0;
	}
	d->disconnect_frontend(d);
remove_rf:
	d->remove_frontend(d, &s->rf);
remove:
	d->remove_frontend(d, &s->memory);
release:
	dvb_dmx_release(&s->demux);
	return ret;
}

enum { TS_BYTES = 188, OUT_PACKETS = AXE_SIZE, TP_OUTPUT = OUT_PACKETS * TS_BYTES };

/* BufferInfo count and QWrite are sampled independently. */
static int ring_pending(u32 consumed, u32 off, u32 count, u32 qwp, u32 again)
{
	u32 n = count - consumed;

	if (count != again)
		return -EAGAIN;
	if (off >= TP_OUTPUT || off % TS_BYTES || n >= OUT_PACKETS)
		return -EOVERFLOW;
	if ((off + n * TS_BYTES) % TP_OUTPUT != qwp)
		return -EAGAIN;
	return n;
}

static int ring_push(unsigned int tag, const u8 *ring, u32 off, int pending)
{
	while (pending > 0) {
		int n = min_t(int, 32, pending);

		n = min_t(int, n, (TP_OUTPUT - off) / TS_BYTES);
		for (int i = 0; i < n; i++) {
			const u8 *ts = ring + off + i * TS_BYTES;

			if (ts[0] != 0x47 || (ts[1] & 0x80) || !(ts[3] & 0x30))
				return -EBADMSG;
		}
		/* Each STV0900 routes P1/P2 to reversed STFE tags. */
		dvb_dmx_swfilter_packets(&streams[tag ^ 1].demux, ring + off, n);
		off = (off + n * TS_BYTES) % TP_OUTPUT;
		pending -= n;
	}
	return 0;
}

/* Synthetic producer only. No live DMA or device register access. */
static ssize_t ring_test(struct file *file, const char __user *buf,
			 size_t len, loff_t *pos)
{
	static DEFINE_MUTEX(test_lock);
	char cmd;
	u8 *rings;
	int ret = 0;

	if (len != 1 || get_user(cmd, buf) || (cmd != '0' && cmd != '1'))
		return -EINVAL;
	if (!mutex_trylock(&test_lock))
		return -EBUSY;
	rings = vzalloc(4 * TP_OUTPUT);
	if (!rings) {
		ret = -ENOMEM;
		goto out;
	}
	for (int pass = 0; pass < 3; pass++) {
		u32 first = pass * 190, count = first + 190;
		u32 off = first * TS_BYTES % TP_OUTPUT;
		u32 qwp = count * TS_BYTES % TP_OUTPUT;
		int n = ring_pending(first, off, count, qwp, count);

		if (n != 190) {
			ret = -EIO;
			goto out;
		}
		for (int tag = 0; tag < 4; tag++) {
			u8 *ring = rings + tag * TP_OUTPUT;

			for (u32 j = first; j < count; j++) {
				u8 *ts = ring + j % OUT_PACKETS * TS_BYTES;

				memset(ts, 0x40 + tag * 8 + (cmd - '0'), TS_BYTES);
				ts[0] = 0x47;
				ts[1] = 1;
				ts[2] = j & 1;
				ts[3] = 0x10 | ((j / 2) & 15);
				ts[4] = j / 2;
				ts[5] = j / 512;
			}
			ret = ring_push(tag, ring, off, n);
			if (ret)
				goto out;
		}
	}
out:
	vfree(rings);
	mutex_unlock(&test_lock);
	return ret ? ret : 1;
}

static const struct proc_ops ring_ops = { .proc_write = ring_test };

#include "idl4k-sec.h"
static struct proc_dir_entry *live_entry, *ring_entry, *tune_entry, *sec_entry;
static struct proc_dir_entry *flow_entry;
static int flow_show(struct seq_file *m, void *unused);

static void release_adapters(int count)
{
	while (count) {
		int i = --count;

		stream_remove(i);
		dvb_unregister_frontend(frontends[i]);
		dvb_frontend_detach(frontends[i]);
		dvb_unregister_adapter(&adapters[i]);
	}
}

static int idl4k_nim_init(void)
{
	struct i2c_adapter *bus;
	int i, ret = -ENODEV;
	u8 mid;

	if (bamp_db > 16 || (bamp_db & 1))
		return -EINVAL;
	bus = i2c_get_adapter(0);
	if (!bus)
		return -ENODEV;
	if (strcmp(dev_name(bus->dev.parent), "st-i2c.0"))
		goto fail;
	/* Confirm both parts before writing to either. */
	for (i = 0; i < ARRAY_SIZE(chips); i++) {
		if (nim_read(bus, 0x68 + i, R0900_MID, &mid) || mid != 0x30)
			goto fail;
		tuners[i].bus = bus;
		tuners[i].addr = i ? 0x63 : 0x60;
		tuners[i].index = i;
		chips[i] = (struct stv0900_config) {
			.demod_address = 0x68 + i,
			.demod_mode = STV0900_DUAL,
			.xtal = 30000000,
			.clkmode = 2,
			.diseqc_mode = STV0900_DISEQC_2_3_PWM,
			.path1_mode = STV0900_SERIAL_PUNCT_CLOCK,
			.path2_mode = STV0900_SERIAL_PUNCT_CLOCK,
			.ts_config_regs = dual_ts,
		};
	}
	for (i = 0; i < ARRAY_SIZE(adapters); i++) {
		struct stv0900_config *cfg = &chips[i / 2];

		pr_notice("AXE DVB attach addr=%02x path=%d\n", cfg->demod_address, i % 2);
		frontends[i] = dvb_attach(stv0900_attach, cfg, bus, i % 2);
		if (!frontends[i]) {
			ret = -ENODEV;
			goto unwind;
		}
		if (i % 2) {
			ret = nim_check(bus, cfg->demod_address);
			if (ret)
				goto detach;
		}
		frontends[i]->tuner_priv = &tuners[i / 2];
		tuners[i / 2].sleep = frontends[i]->ops.sleep;
		frontends[i]->ops.sleep = nim_sleep;
		frontends[i]->ops.tuner_ops.set_frequency = nim_frequency;
		frontends[i]->ops.tuner_ops.get_frequency = nim_get_frequency;
		frontends[i]->ops.tuner_ops.set_bandwidth = nim_bandwidth;
		sec_install(frontends[i], i);
		ret = dvb_register_adapter(&adapters[i], "IDL4K STV0900",
					   THIS_MODULE, &bus->dev, numbers);
		if (ret < 0)
			goto detach;
		ret = dvb_register_frontend(&adapters[i], frontends[i]);
		if (!ret) {
			ret = stream_add(i);
			if (ret)
				dvb_unregister_frontend(frontends[i]);
		}
		if (ret) {
			dvb_unregister_adapter(&adapters[i]);
			goto detach;
		}
	}
	for (i = 0; i < ARRAY_SIZE(chips); i++) {
		ret = nim_check_tuner(&tuners[i]);
		if (ret) {
			release_adapters(ARRAY_SIZE(adapters));
			goto fail;
		}
	}
	pr_notice("AXE DVB registered 4 frontends with tuner callbacks\n");
	sec_entry = proc_create("axe_sec", 0600, NULL, &sec_ops);
	if (!sec_entry) {
		ret = -ENOMEM;
		goto unwind;
	}
	live_entry = proc_create("axe_live", 0600, NULL, &service_ops);
	if (!live_entry) {
		proc_remove(sec_entry);
		sec_shutdown();
		ret = -ENOMEM;
		goto unwind;
	}
	ring_entry = proc_create("axe_ring_test", 0200, NULL, &ring_ops);
	if (!ring_entry)
		pr_err("AXE ring test unavailable\n");
	tune_entry = proc_create_single("axe_tune", 0444, NULL, nim_show);
	if (!tune_entry)
		pr_err("AXE cannot create /proc/axe_tune\n");
	flow_entry = proc_create_single("axe_flow", 0400, NULL, flow_show);
	if (!flow_entry)
		pr_err("AXE cannot create /proc/axe_flow\n");
	if (idle_pm) {
		mutex_lock(&sec_lock);
		idle_enter();
		mutex_unlock(&sec_lock);
	}
	return 0;
detach:
	dvb_frontend_detach(frontends[i]);
unwind:
	release_adapters(i);
fail:
	pr_err("AXE DVB probe failed rc=%d\n", ret);
	i2c_put_adapter(bus);
	return ret;
}
#ifdef MODULE
static void __exit idl4k_nim_exit(void)
{
	proc_remove(sec_entry);
	sec_shutdown();
	mutex_lock(&sec_lock);
	idle_pm = false;
	if (idle_leave())
		pr_err("AXE idle restore failed on unload\n");
	mutex_unlock(&sec_lock);
	proc_remove(live_entry);
	proc_remove(ring_entry);
	proc_remove(tune_entry);
	proc_remove(flow_entry);
	release_adapters(ARRAY_SIZE(adapters));
	i2c_put_adapter(tuners[0].bus);
	pr_notice("AXE DVB detached\n");
}

module_init(idl4k_nim_init);
module_exit(idl4k_nim_exit);
MODULE_LICENSE("GPL");
#include "axe-version.h"
MODULE_VERSION(AXE_VERSION "-" __stringify(AXE_SIZE));
#else
static ssize_t start_dvb(struct file *file, const char __user *buf,
			 size_t len, loff_t *pos)
{
	static atomic_t started = ATOMIC_INIT(0);
	char cmd[2];
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!len || len > sizeof(cmd))
		return -EINVAL;
	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	if (cmd[0] != '1' || (len == 2 && cmd[1] != '\n'))
		return -EINVAL;
	if (atomic_xchg(&started, 1))
		return -EALREADY;
	ret = idl4k_nim_init();
	return ret ? ret : (ssize_t)len;
}

static const struct proc_ops start_ops = { .proc_write = start_dvb };

static int __init register_dvb_start(void)
{
	return proc_create("axe_dvb_start", 0200, NULL, &start_ops) ? 0 : -ENOMEM;
}
late_initcall_sync(register_dvb_start);
#endif

/* STM clock-stx7108.c: CKGA1 outputs 9 and 14 use PLL0LS, not HS.
 * Report configured rates in kHz assuming the board's 30 MHz reference.
 */
static u32 transport_clock(void __iomem *a, unsigned int id)
{
	u32 src = (readl(a + 0x14) >> (2 * id)) & 3;
	u32 cfg, m, n, rate, bank, div;

	if (src == 3)
		return 0;
	if (!src) {
		rate = 30000;
		bank = 0;
	} else {
		if (readl(a + 0x10) & BIT(src - 1))
			return 0;
		cfg = readl(a + 4 * (src - 1));
		m = cfg & (src == 1 ? 7 : 255);
		n = (cfg >> 8) & 255;
		if (!m && src == 1)
			return 0;
		rate = 60000 * n / (m ?: 1);
		rate >>= src == 1 ? 1 : ((cfg >> 16) & 7);
		bank = src + 1;
	}
	div = (readl(a + 0x800 + bank * 0x100 + id * 4) & 31) + 1;
	return rate / div;
}

enum { TP_RECORDS = 64, TP_STRIDE = 200, TP_INPUT = TP_RECORDS * TP_STRIDE };
enum { GUARD_BYTES = 64, OUTPUT_OFFSET = TP_INPUT + GUARD_BYTES };
enum { PID_OFFSET = ALIGN(OUTPUT_OFFSET, 4096), RING_SIZE = TP_OUTPUT + GUARD_BYTES };

#include "quad-combo.h"

#include "quad-boundary.h"
static bool gated;
struct stfe_test {
	struct axe_boundary gate[4];
	u32 *admit[4], saved_base[4];
	void __iomem *s, *nodes;
	bool unsafe;
	u8 *output[4];
	struct device *dma_dev;
	dma_addr_t out_bus[4];
	u32 consumed[4];
	u32 peak[4], offset[4], skipped[4], full[4];
};

static int xp70_test(const dma_addr_t *bus, bool *retain,
			    struct stfe_test *st);

static int quad_test(struct stfe_test *st)
{
	const struct platform_device_info info = {
		.name = "idl4k-stfe-test",
		.id = PLATFORM_DEVID_NONE,
		.dma_mask = DMA_BIT_MASK(32),
	};
	enum { TABLE = PID_OFFSET,
	       SIZE = TABLE + 4096 };
	bool retain = false;
	struct platform_device *pdev;
	void *cpu[4] = {};
	dma_addr_t bus[4];
	int i, j, ret;

	pdev = platform_device_register_full(&info);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (ret)
		goto out;
	st->dma_dev = &pdev->dev;
	for (i = 0; i < 4; i++) {
		u32 start, end;

		cpu[i] = dma_alloc_coherent(&pdev->dev, SIZE, &bus[i], GFP_KERNEL);
		if (!cpu[i]) {
			ret = -ENOMEM;
			goto out;
		}
		if (!IS_ALIGNED(bus[i], 64) || bus[i] < 0x70000000 ||
		    bus[i] > 0x80000000U - SIZE) {
			pr_err("AXE DMA invalid IB%d bus=%pad\n", i, &bus[i]);
			ret = -ERANGE;
			goto out;
		}
		st->admit[i] = cpu[i] + TABLE;
		st->output[i] = dma_alloc_noncoherent(st->dma_dev, RING_SIZE,
				&st->out_bus[i], DMA_BIDIRECTIONAL, GFP_KERNEL);
		if (!st->output[i]) {
			ret = -ENOMEM;
			goto out;
		}
		if (!IS_ALIGNED(st->out_bus[i], 64) || st->out_bus[i] < 0x70000000 ||
		    st->out_bus[i] > 0x80000000U - RING_SIZE ||
		    !dma_need_sync(st->dma_dev, st->out_bus[i])) {
			ret = -ERANGE;
			goto out;
		}
		memset(st->output[i], 0xa0 + i, RING_SIZE);
		dma_sync_single_for_device(st->dma_dev, st->out_bus[i], RING_SIZE,
					   DMA_BIDIRECTIONAL);
		start = bus[i];
		end = start + SIZE - 1;
		for (j = 0; j < i; j++)
			if (start <= bus[j] + SIZE - 1 && end >= bus[j]) {
				ret = -EINVAL;
				goto out;
			}
		memset(cpu[i], 0xa0 + i, SIZE);
	}
	mb();
	for (i = 0; i < 4; i++) {
		if (memchr_inv(cpu[i], 0xa0 + i, SIZE)) {
			ret = -EIO;
			goto out;
		}
		pr_notice("AXE DMA channel=%d in=%08x out=%08x\n", i,
			  (u32)bus[i], (u32)st->out_bus[i]);
	}
	for (i = 0; i < 4; i++)
		memset(st->admit[i], 0, 4096);
	dma_wmb();
	ret = xp70_test(bus, &retain, st);
	if (retain || st->unsafe) {
		pr_err("AXE DMA retaining rings until power off\n");
		return -EIO;
	}
	mb();
	for (i = 0; i < 4; i++)
		dma_sync_single_for_cpu(st->dma_dev, st->out_bus[i], RING_SIZE,
					DMA_BIDIRECTIONAL);
	for (i = 0; i < 4; i++)
		if (memchr_inv(cpu[i] + TP_INPUT, 0xa0 + i, GUARD_BYTES) ||
		    memchr_inv(st->output[i] + TP_OUTPUT, 0xa0 + i, GUARD_BYTES)) {
			pr_err("AXE DMA guard damaged channel=%d\n", i);
			ret = -EIO;
		}
out:
	for (i = 0; i < 4; i++)
		if (st->output[i])
			dma_free_noncoherent(st->dma_dev, RING_SIZE, st->output[i],
					     st->out_bus[i], DMA_BIDIRECTIONAL);
	for (i = 0; i < 4; i++)
		if (cpu[i])
			dma_free_coherent(&pdev->dev, SIZE, cpu[i], bus[i]);
	platform_device_unregister(pdev);
	return ret;
}

struct tp2_section {
	unsigned int offset;
	const u32 *words;
	unsigned int count;
};

#include "tp2_payload.h"

extern int idl4k_tp_irq(void);

#define TP_CTRL 0x2d000
#define TP_SET 0x2d024
#define TP_STATUS 0x2d040
#define TP_CLEAR 0x2d048
#define TP_MASK 0x2d04c

#include "quad-events.h"
struct tp_test {
	struct axe_events events;
	void __iomem *regs;
	struct completion ack;
	unsigned int acks, debug;
};

static irqreturn_t tp_interrupt(int irq, void *data)
{
	struct tp_test *t = data;
	u32 status = readl(t->regs + TP_STATUS);

	u32 extra = status & AXE_EVENTS & readl(t->regs + TP_MASK);

	axe_events_ack(t->regs, &t->events, extra);
	if (!extra && !(status & (BIT(31) | 1)))
		return IRQ_NONE;
	if (status & BIT(31)) {
		writel(status & 0xfffe0000, t->regs + TP_CLEAR);
		writel(BIT(31), t->regs + TP_SET);
		t->debug++;
	}
	if (status & 1) {
		writel(1, t->regs + TP_CLEAR);
		readl(t->regs + TP_STATUS);
		t->acks++;
		complete(&t->ack);
	}
	return IRQ_HANDLED;
}

static int tp_reset(void __iomem *r)
{
	int i;

	writel(0, r + TP_CTRL + 0x0c);
	writel(1, r + TP_CTRL);
	for (i = 0; i < 100; i++) {
		if (readl(r + TP_CTRL + 4) & 1)
			return 0;
		msleep(1);
	}
	return -ETIMEDOUT;
}

static int tp_boot(struct tp_test *t, int irq)
{
	static const u32 params[] = { 16, 384, 256, 256, 96, 32, 32, 16650000, 7 };
	void __iomem *r = t->regs;
	unsigned int i, j;
	u32 api, checksum;

	writel(0, r + TP_MASK);
	writel(~0U, r + TP_CLEAR);
	for (i = 0; i < ARRAY_SIZE(tp2_sections); i++) {
		const struct tp2_section *s = &tp2_sections[i];

		for (j = 0; j < s->count; j++)
			writel(s->words[j], r + s->offset + 4 * j);
	}
	writel(0xf0000000, r + 0x18);
	pr_notice("AXE XP70 loaded %zu sections, starting\n", ARRAY_SIZE(tp2_sections));
	writel(BIT(31) | 1, r + TP_MASK);
	for (i = 0; i < 2; i++) {
		writel(1, r + TP_CLEAR);
		reinit_completion(&t->ack);
		if (i)
			for (j = 0; j < ARRAY_SIZE(params); j++)
				writel(params[j], r + 0x20 + 4 * j);
		enable_irq(irq);
		if (!i) {
			writel(2, r + TP_CTRL + 0x14);
			writel(1, r + TP_CTRL + 0x0c);
		} else {
			writel(0x8000, r + TP_SET);
		}
		if (!wait_for_completion_timeout(&t->ack, msecs_to_jiffies(500))) {
			disable_irq(irq);
			pr_err("AXE XP70 ACK%u timeout status=%08x data=%08x\n",
			       i + 1, readl(r + TP_STATUS), readl(r + 0x18));
			return -ETIMEDOUT;
		}
		disable_irq(irq);
		pr_notice("AXE XP70 ACK%u OK\n", i + 1);
	}
	api = readl(r + 0x10);
	checksum = readl(r + 0x14);
	pr_notice("AXE XP70 API=%08x checksum=%08x\n", api, checksum);
	if ((api & ~0xffU) != 0x82500 || checksum != 0x29f3c)
		return -EIO;
	for (i = 0x54; i < 0x9c; i += 12)
		pr_notice("AXE XP70 layout +%02x %08x %08x %08x\n",
			  i, readl(r + i), readl(r + i + 4), readl(r + i + 8));
	if (readl(r + 0x64) != 0x4620 || readl(r + 0x6c) != 0x4a20 ||
	    readl(r + 0x70) != 0x4d20 || readl(r + 0x74) != 0x5020 ||
	    readl(r + 0x78) != 0x9020 || readl(r + 0x90) != 0x9c20)
		return -EINVAL;
	return t->acks == 2 ? 0 : -EIO;
}

/* No fixed video slots in SAT>IP mode. PID, mapping and output slot
 * share the same absolute index across all four vDevices.
 */
static unsigned int pid_index(unsigned int ch, unsigned int i)
{
	BUILD_BUG_ON(4 * PID_SLOTS != 256);
	BUILD_BUG_ON(0x5020 + 4 * PID_SLOTS * 64 != 0x9020);
	return ch * PID_SLOTS + i;
}

static void tp_slot(void __iomem *slot, int ch)
{
	int i;

	for (i = 0; i < 64; i += 4)
		writel(0, slot + i);
	writew(0x400, slot);
	writel(0x001f4c07, slot + 0xc);
	writew(0xffff, slot + 8);
	writew(0xffff, slot + 0x10);
	writew(ch, slot + 0x12);
	writew(2, slot + 6);
	writeb(0xe4, slot + 0x1a);
	writew(0xe000, slot + 0x1c);
}

static DEFINE_MUTEX(service_lock);
static struct task_struct *worker;
static void __iomem *live_regs;
static DECLARE_COMPLETION(started);
static int service_rc;
static unsigned int polls, adds, removes, fixes;
static struct live_pid {
	u16 pid, refs;
} filters[4][PID_SLOTS];
static int feed_slot[4][PID_SLOTS];
static u16 applied[4][PID_SLOTS];
static unsigned int dvr_feeds[4];
static bool dvr_tail[4];
static unsigned int feed_count[4]; /* STFE channel, includes shared PIDs */

static bool pid_dirty[4];
static int set_pid(void __iomem *r, int ch, int i, u16 want)
{
	unsigned int index = pid_index(ch, i);
	unsigned int offset = 2 * index;
	void __iomem *pid = r + 0x4a20 + offset;
	void __iomem *slot = r + 0x5020 + 64 * index;
	bool enable = want != PID_UNUSED;

	if (readw(r + 0x4d20 + offset) != index || readw(slot + 0x12) != ch)
		return -EIO;
	if (enable)
		writeb(0, slot + 3);
	writew(want, pid);
	pid_dirty[ch] = true;
	writeb(enable ? 3 : 0, slot + 3);
	return readw(pid) == want && readb(slot + 3) == (enable ? 3 : 0) ? 0 : -EIO;
}

static int live_feed(struct dvb_demux_feed *feed, bool start)
{
	struct axe_dmx *s = container_of(feed->demux, struct axe_dmx, demux);
	int ch = (s - streams) ^ 1;
	struct live_pid *table = filters[ch];
	bool dvr = feed->type == DMX_TYPE_TS &&
		   (feed->ts_type & (TS_PACKET | TS_DEMUX)) == TS_PACKET;
	int i, free = -1, ret = 0;
	int *owner = &feed_slot[ch][feed->index];

	mutex_lock(&pid_lock);
	if (!start) {
		if (!*owner)
			goto out;
		i = *owner - 1;
		*owner = 0;
		if (!--table[i].refs)
			removes++;
		/* dmxdev holds dev.mutex through stop_filtering. Serialize
		 * against swfilter until the worker sees the closed input.
		 */
		mutex_lock(&delivery_lock);
		feed_count[ch]--;
		if (dvr && !--dvr_feeds[ch]) {
			/* A section stop/restart must not discard a readable tail. */
			/* Retry on first reopen even if the last-stop flush
			 * could not exclude a concurrent reader. */
			dvr_tail[ch] = gated;
			if (gated && !feed_count[ch]) {
				lockdep_assert_held(&s->dev.mutex);
				dvr_tail[ch] = axe_dvr_flush_locked(ch ^ 1, tune_epoch[ch ^ 1], "last");
			}
		}
		if (gated && !feed_count[ch]) {
			/* Force the worker through disable + empty even if the
			 * same PID is reopened before its next poll. */
			int a = ch ^ 1;

			WRITE_ONCE(tune_epoch[a], tune_epoch[a] + 1);
		}
		mutex_unlock(&delivery_lock);
		goto out;
	}
	if (!live_regs) {
		ret = -ENODEV;
		goto out;
	}
	if (*owner || feed->pid > 0x1fff) {
		ret = -EINVAL;
		goto out;
	}
	for (i = 0; i < PID_SLOTS; i++) {
		/* Preserve a pending removal if the PID returns before sync. */
		if (!table[i].refs && (free < 0 || applied[ch][i] == feed->pid))
			free = i;
		if (table[i].refs && table[i].pid == feed->pid)
			break;
	}
	if (i == PID_SLOTS) {
		if (free < 0) {
			ret = -ENOSPC;
			goto out;
		}
		i = free;
		table[i].pid = feed->pid;
		adds++;
	}
	table[i].refs++;
	*owner = i + 1;
	mutex_lock(&delivery_lock);
	if (dvr) {
		if (!dvr_feeds[ch] && dvr_tail[ch]) {
			lockdep_assert_held(&s->dev.mutex);
			axe_dvr_flush_locked(ch ^ 1, tune_epoch[ch ^ 1], "reopen");
			dvr_tail[ch] = false;
		}
		dvr_feeds[ch]++;
	}
	feed_count[ch]++;
	mutex_unlock(&delivery_lock);
out:
	mutex_unlock(&pid_lock);
	return ret;
}

static void check_dreq(struct stfe_test *st, void __iomem *r, int ch,
		       u32 base)
{
	void __iomem *w = st->nodes + 32 * ch + 8;
	void __iomem *p = r + 0x18c0 + 4 * ch;
	void __iomem *l = st->s + 0xe40 + 4 * ch;
	u32 wp = readl(w), rp = readl(p), lev = readl(l);
	u32 fill;

	if (wp - base >= TP_INPUT || rp - base >= TP_INPUT || (rp - base) % TP_STRIDE)
		return;
	fill = axe_fill(wp - base, rp - base);
	if (fill <= TP_RECORDS / 2 || fill <= lev ||
	    readl(st->s + 0xe00 + 4 * ch) != TP_RECORDS ||
	    readl(st->s + 0xc24) != 15 || readl(st->s + 0xc08) ||
	    readl(w) != wp || readl(p) != rp || readl(l) != lev || kthread_should_stop())
		return;
	writel(fill / 2, l);
	readl(l);
	fixes++;
}

#include "quad-pat.h"
#define AXE_PID_RUNS
#define AXE_DVR_BLOCK
#include "quad-runs.h"
#include "quad-batch.h"

static int dma_cc_set(const char *val, const struct kernel_param *kp)
{
	bool enable;
	int ret = kstrtobool(val, &enable);

	if (ret)
		return ret;
	mutex_lock(&delivery_lock);
	if (dma_cc != enable) {
		for (int ch = 0; ch < 4; ch++)
			cc_reset[ch] = true;
		dma_cc = enable;
	}
	mutex_unlock(&delivery_lock);
	return 0;
}

static const struct kernel_param_ops dma_cc_ops = {
	.set = dma_cc_set,
	.get = param_get_bool,
};
module_param_cb(dma_cc, &dma_cc_ops, &dma_cc, 0644);
MODULE_PARM_DESC(dma_cc, "Monitor DMA continuity for active PID filters (default off)");

/* Preserve the last session through stop. Never dereference a live DMA
 * allocation from procfs, or hold the delivery lock during formatting. */
struct flow_sample {
	u32 drained, discarded, bad, peak, full;
	struct run_stats runs;
};
static struct flow_sample flow[4];
/* pid_lock protects the mapping lifetime and the final post-STOP sample. */
#define TP_PUSH_FAILURES 0x44dc
static u32 last_push_failures;

static int flow_show(struct seq_file *m, void *unused)
{
	struct flow_sample snap[4];
	struct cc_stats cc[4];
	bool enabled;
	u32 failures;

	mutex_lock(&pid_lock);
	failures = live_regs ? readl(live_regs + TP_PUSH_FAILURES) : last_push_failures;
	mutex_unlock(&pid_lock);
	seq_printf(m, "push_failures=%u\n", failures);
	mutex_lock(&delivery_lock);
	memcpy(snap, flow, sizeof(snap));
	memcpy(cc, cc_totals, sizeof(cc));
	enabled = dma_cc;
	mutex_unlock(&delivery_lock);
	for (int i = 0; i < 4; i++) {
		struct flow_sample *s = &snap[i];
		struct run_stats *r = &s->runs;
		struct cc_stats *c = &cc[i ^ 1];

		seq_printf(m, "adapter=%d drained=%u discarded=%u bad=%u peak=%u full=%u fast=%u fallback=%u"
			   " dma_cc=%u cc_packets=%u cc_start_gaps=%u cc_gaps=%u cc_headers=%u",
			   i, s->drained, s->discarded, s->bad, s->peak, s->full,
			   r->packets, r->fallback, enabled, c->packets, c->start_gaps,
			   c->gaps, c->headers);
		seq_printf(m, " dvr_size=%u dvr_peak=%u dvr_overflows=%u dvr_error_bytes=%u"
			   " dvr_short=%u dvr_skipped=%u fb_section=%u fb_disabled=%u"
			   " fb_feed=%u fb_mmap=%u fb_closed=%u fb_error=%u fb_space=%u\n",
			   r->size, r->peak, (u32)atomic_read(&streams[i].dvr_overflows),
			   (u32)atomic_read(&streams[i].dvr_error_bytes),
			   r->short_writes, r->skipped, r->section, r->disabled,
			   r->feed, r->mmap, r->closed, r->error, r->space);
	}
	return 0;
}

/* XP70 is the sole writer. SH4 purges L1/L2 when returning the range
 * to the device. Include both partial lines on every handoff.
 */
static void cached_batch(struct stfe_test *st, int ch, u32 off, int count)
{
	while (count) {
		int n = min_t(int, count, (TP_OUTPUT - off) / TS_BYTES);
		u32 start = round_down(off, 32U);
		u32 len = ALIGN(off + n * TS_BYTES, 32) - start;

		dma_sync_single_range_for_cpu(st->dma_dev, st->out_bus[ch],
					      start, len, DMA_BIDIRECTIONAL);
		quad_batch(ch, st->output[ch], off, n);
		dma_sync_single_range_for_device(st->dma_dev, st->out_bus[ch],
						 start, len, DMA_BIDIRECTIONAL);
		count -= n;
		off = 0;
	}
}

static int drain_channel(struct stfe_test *st, void __iomem *r, int ch, bool final)
{
	void __iomem *b = r + 0x9020 + 32 * ch;
	u32 count = readl(b + 0x1c), qwp = readl(b + 0x14);
	u32 off = st->offset[ch];
	int n = ring_pending(st->consumed[ch], off, count, qwp, readl(b + 0x1c));
	bool overrun = false;

	/* Only acknowledge a lost lap if both producer counters agree
	 * with the previous cursor. Never deliver overwritten packets. */
	if (n == -EOVERFLOW && !final && off < TP_OUTPUT && !(off % TS_BYTES)) {
		u32 pending = count - st->consumed[ch];

		if (pending >= OUT_PACKETS && pending <= 0x7fffffff &&
		    (off + pending % OUT_PACKETS * TS_BYTES) % TP_OUTPUT == qwp) {
			overrun = true;
			n = pending;
			st->full[ch]++;
		}
	}

	if (n == -EAGAIN && !final) {
		st->skipped[ch]++;
		return 0;
	}
	if (n < 0)
		return n;
	if (n) {
		st->peak[ch] = max(st->peak[ch], (u32)n);
		dma_rmb();
		if (n == OUT_PACKETS - 1)
			st->full[ch]++;
		int a = ch ^ 1;
		struct axe_boundary *g = &st->gate[a];

		mutex_lock(&delivery_lock);
		if (overrun || (gated && (!feed_count[ch] || g->closed ||
			      g->epoch != READ_ONCE(tune_epoch[a]) ||
			      !(READ_ONCE(stream_locks) & BIT(a))))) {
			g->discarded += n;
			cc_reset[ch] = true;
		} else {
			cached_batch(st, ch, off, n);
		}
		flow[a] = (struct flow_sample) {
			.drained = count, .discarded = g->discarded, .bad = bad_ts[ch],
			.peak = st->peak[ch], .full = st->full[ch],
			.runs = run_stats[a],
		};
		mutex_unlock(&delivery_lock);
		mb();
		writel(qwp, b + 8);
		if (readl(b + 8) != qwp)
			return -EIO;
		st->offset[ch] = qwp;
		st->consumed[ch] = count;
	}
	if (final) {
		if (readl(b + 8) != qwp || readl(b + 0x14) != qwp ||
		    readl(b + 0x1c) != count)
			return -EIO;
		pr_notice("AXE drain ch=%d count=%u tail=%d read=%u peak=%u/%u\n",
			  ch, count, n, qwp, st->peak[ch], OUT_PACKETS);
		pr_notice("AXE ring ch=%d skips=%u full=%u bad=%u\n",
			  ch, st->skipped[ch], st->full[ch], bad_ts[ch]);
		quad_report(ch);
	}
	return 0;
}

#include "quad-gate.h"

/* Rebuild only on changes, so moving a PID between slots cannot lose it. */
static void publish_pids(struct stfe_test *st)
{
	static u32 table[AXE_PID_WORDS]; /* serialized by pid_lock */

	for (int ch = 0; ch < 4; ch++) {
		if (!pid_dirty[ch])
			continue;
		memset(table, 0, sizeof(table));
		for (int i = 0; i < PID_SLOTS; i++)
			axe_pid_change(table, applied[ch][i], true);
		memcpy(st->admit[ch], table, sizeof(table));
		pid_dirty[ch] = false;
	}
	dma_wmb();
}


static bool wait_for_feed(void)
{
	while (!kthread_should_stop()) {
		u8 wanted, locks;

		mutex_lock(&pid_lock);
		wanted = requested_adapters();
		locks = READ_ONCE(stream_locks);
		mutex_unlock(&pid_lock);
		if (wanted & locks) {
			pr_notice("AXE gate start locks=%x feeds=%x\n", locks, wanted);
			return !kthread_should_stop();
		}
		msleep_interruptible(10);
	}
	return false;
}

/* Rotate the first drain only; hardware channel mapping stays fixed. */
static bool rotate_drain = true;
module_param(rotate_drain, bool, 0644);
MODULE_PARM_DESC(rotate_drain, "Rotate the first channel drained on each pass");

static int serve(struct stfe_test *st, void __iomem *r, const dma_addr_t *bus,
		 u8 *started_ib, struct axe_events *events)
{
	u32 last_event = 0;
	unsigned int first = 0;
	unsigned int synced_adds = 0, synced_removes = 0;
	u8 synced_locks = 0xff;
	u8 feeds = 0;
	unsigned long next = jiffies;
	int ret = 0;

	while (!kthread_should_stop() && !READ_ONCE(service_rc)) {
		u32 event = READ_ONCE(events->dreq);
		bool check = time_after_eq(jiffies, next) || last_event != event;

		last_event = event;

		if (check)
			next = jiffies + HZ;
		if (readl(st->s + 0xc08) || readl(st->s + 0xc24) != 15) {
			ret = -EIO;
			break;
		}
		for (int i = 0; i < 4; i++) {
			int ch = (first + i) & 3;

			if (check)
				check_dreq(st, r, ch, bus[ch]);
			ret = drain_channel(st, r, ch, false);
			if (ret)
				goto done;
		}
		first = READ_ONCE(rotate_drain) ? (first + 1) & 3 : 0;
		mutex_lock(&pid_lock);
		/* Enable once per LIVE session. Never reset a running FIFO. */
		u8 locks = gated ? READ_ONCE(stream_locks) : 0xf;
		/* Feed ownership and effective locks are compared under pid_lock. */

		for (int a = 0; gated && a < 4; a++) {
			int ch = a ^ 1;
			struct axe_boundary *g = &st->gate[a];
			bool closed = g->closed;
			void __iomem *b = r + 0x9020 + 32 * ch;
			u32 epoch = READ_ONCE(tune_epoch[a]);
			bool empty = closed && readl(b + 0x1c) == st->consumed[ch] &&
				     readl(b + 0x14) == st->offset[ch] &&
				     readl(b + 0x1c) == st->consumed[ch];

			if (!boundary_ready(g, epoch, locks & BIT(a), empty))
				locks &= ~BIT(a);
			else if (closed)
				pr_notice("AXE boundary adapter=%d epoch=%u discarded=%u dvr_bytes=%zd\n",
					  a, epoch, g->discarded,
					  (ssize_t)dvb_ringbuffer_avail(&streams[a].dev.dvr_buffer));
		}
		/* A shared PID only changes hardware on its first/last reference.
		 * Compare locks after boundary_ready, including delayed reopens.
		 */
		if (adds != synced_adds || removes != synced_removes ||
		    locks != synced_locks) {
			feeds = gated ? requested_adapters() : 0xf;
			ret = sync_filters(r, locks);
			if (ret) {
				mutex_unlock(&pid_lock);
				break;
			}
			publish_pids(st);
			synced_adds = adds;
			synced_removes = removes;
			synced_locks = locks;
		}
		u8 pending = pending_inputs(locks, feeds, *started_ib);

		for (int ch = 0; ch < 4; ch++) {
			void __iomem *ib = st->s + 0x40 * ch;

			if (!(pending & BIT(ch)))
				continue;
			/* Vendor StfeEnable 0x581ca: write 3; GetIBEnableStatus tests bit 0. */
			writel(3, ib + 0x30);
			u32 sys = readl(ib + 0x30);
			if (!(sys & BIT(0))) {
				ret = -EIO;
				break;
			}
			*started_ib |= BIT(ch);
			pr_notice("AXE gate IB%d adapter=%d locks=%x feeds=%x sys=%x status=%08x\n",
				  ch, ch ^ 1, locks, feeds, sys, readl(ib + 0x28));
		}
		mutex_unlock(&pid_lock);
		if (ret)
			break;
		WRITE_ONCE(polls, polls + 1);
		if (gated && OUT_PACKETS == 21504 && *started_ib)
			usleep_range(6000, 7000);
		else
			usleep_range(1000, 1500);
	}
done:
	return ret;
}

static int tp_bind(void __iomem *r, unsigned int ch, u32 out)
{
	void __iomem *buffer = r + 0x9020 + 32 * ch;
	unsigned int first = pid_index(ch, 0);
	void __iomem *pid = r + 0x4a20 + 2 * first;
	void __iomem *map = r + 0x4d20 + 2 * first;
	void __iomem *vdev = r + 0x4620 + 64 * ch;
	int i;

	for (i = 0; i < 32; i += 4)
		writel(0, buffer + i);
	writel(out, buffer);
	writel(TP_OUTPUT, buffer + 4);
	writel(AXE_THRESHOLD, buffer + 0x18);
	for (i = 0; i < PID_SLOTS; i++) {
		unsigned int index = pid_index(ch, i);
		void __iomem *slot = r + 0x5020 + 64 * index;

		writew(PID_UNUSED, pid + 2 * i);
		tp_slot(slot, ch);
		writew(index, map + 2 * i);
		if (readw(map + 2 * i) != index ||
		    readw(slot + 0x12) != ch || readb(slot + 3) ||
		    readw(pid + 2 * i) != PID_UNUSED)
			return -EIO;
	}
	writew(0xffff, vdev + 0x10);
	for (i = 0; i < 64; i += 4)
		if (i != 0x10)
			writel(0, vdev + i);
	writew(0xffff, vdev + 0x28);
	writew(0xffff, vdev + 0x34);
	writel(0x41000, vdev + 0x20);
	writew(first, vdev + 0x12);
	writew(PID_SLOTS, vdev + 0x14);
	writew(1, vdev + 0x16);
	writew(ch, vdev + 0x10);
	if (readw(vdev + 0x10) != ch || readw(vdev + 0x12) != first ||
	    readw(vdev + 0x14) != PID_SLOTS ||
	    readl(buffer) != out || readl(buffer + 4) != TP_OUTPUT)
		return -EIO;
	return 0;
}

/* IRQ disabled on entry and exit. On any failure reset instead of
 * issuing another command that could consume a delayed ACK. */
static int tp_live(struct tp_test *t, int irq, int ch, u32 bus)
{
	void __iomem *r = t->regs, *desc = r + 0x45e8;
	unsigned int before = t->acks;
	unsigned long ok;

	writel(1, r + TP_CLEAR);
	reinit_completion(&t->ack);
	writel(ch, desc);
	writel(bus, desc + 4);
	writel(bus ? TP_RECORDS : 0, desc + 8);
	writel(bus ? TP_STRIDE : 0, desc + 12);
	readl(desc + 12);
	enable_irq(irq);
	writel(bus ? 1 : 0x100, r + TP_SET);
	ok = wait_for_completion_timeout(&t->ack, msecs_to_jiffies(500));
	disable_irq(irq);
	pr_notice("AXE LIVE %s ch=%d acks=%u status=%08x\n",
		  bus ? "start" : "stop", ch, t->acks, readl(r + TP_STATUS));
	if (!ok)
		return -ETIMEDOUT;
	return t->acks == before + 1 ? 0 : -EIO;
}

static bool stfe_idle(void __iomem *s)
{
	int ch;

	if (readl(s + 0xa08) || (readl(s + 0xa0c) & 15) != 15 ||
	    readl(s + 0xc24) || readl(s + 0xc1c) != 0xfff ||
	    readl(s + 0xc08) || readl(s + 0xc40))
		return false;
	for (ch = 0; ch < 4; ch++)
		if (readl(s + 0x40 * ch + 0x30))
			return false;
	return true;
}

static int tp_cycle(struct tp_test *t, int irq, const dma_addr_t *bus,
			   struct stfe_test *st, bool active)
{
	void __iomem *s = st->s, *nodes = st->nodes;
	int ch, j, ret = 0;
	u32 stopped_wp[4];
	int published = 0;
	u8 started_ib = 0;

	if (!stfe_idle(s))
		return -EBUSY;
	for (ch = 0; ch < 4; ch++)
		if (readl(s + 0x40 * ch + 0xc))
			return -EBUSY;
	st->unsafe = true;
	writel(0, s + 0xc40);
	if (readl(s + 0xc40))
		return -EIO;
	for (ch = 0; ch < 4; ch++) {
		u32 start = bus[ch], end = start + TP_INPUT - 1;
		u32 fifo = 0x180 + 0x3c0 * ch;
		u32 desc[] = { start, end, start, TP_STRIDE, start, end,
			       fifo, fifo + 0x3bf };
		void __iomem *entry = nodes + 32 * ch;

		for (j = 0; j < ARRAY_SIZE(desc); j++)
			writel(desc[j], entry + 4 * j);
		for (j = 0; j < ARRAY_SIZE(desc); j++)
			if (readl(entry + 4 * j) != desc[j]) {
				pr_err("AXE STFE node %d word %d mismatch\n", ch, j);
				ret = -EIO;
				goto cleanup;
			}
	}
	pr_notice("AXE STFE nodes verified 4/4\n");
	for (ch = 0; ch < 4; ch++) {
		ret = tp_live(t, irq, ch, bus[ch]);
		if (ret)
			goto cleanup;
	}
	for (ch = 0; ch < 4; ch++) {
		void __iomem *base = s + 0x800 + 4 * ch;
		void __iomem *setup = s + 0x40 * ch + 0xc;
		u32 addr = bus[ch] + PID_OFFSET;

		ret = axe_dreq(s, ch);
		if (ret)
			break;
		st->saved_base[ch] = readl(base);
		published++;
		writel(addr, base);
		if (readl(base) != addr) {
			ret = -EIO;
			break;
		}
		writel(AXE_PID_SETUP, setup);
		if (readl(setup) != AXE_PID_SETUP) {
			ret = -EIO;
			break;
		}
	}
	if (active && !ret) {
		struct axe_events *e = &t->events;

		writel(BIT(31) | 1 | AXE_EVENTS, t->regs + TP_MASK);
		enable_irq(irq);
		ret = serve(st, t->regs, bus, &started_ib, e);
		for (ch = 0; ch < 4; ch++)
			memset(st->admit[ch], 0, AXE_PID_WORDS * sizeof(u32));
		dma_wmb();
		msleep(10);
		disable_irq(irq);
		writel(BIT(31) | 1, t->regs + TP_MASK);
		pr_notice("AXE events seen=%x signals=%u blocks=%u dreq=%u inject=%x invalid=%u\n",
			  e->seen, e->signals, e->blocks, e->dreq, e->inject, e->invalid);
		if (e->invalid)
			ret = -EIO;
	}
	if (active) {
		for (ch = 0; ch < 4; ch++) {
			void __iomem *ib = s + 0x40 * ch;
			u32 sys = readl(ib + 0x30), status = readl(ib + 0x28);

			writel(0, ib + 0x30);
			if (readl(ib + 0x30) || (sys & 1) != !!(started_ib & BIT(ch)))
				ret = -EIO;
			pr_notice("AXE STFE active IB%d sys=%x status=%08x lock=%u\n",
				  ch, sys, status, !!(status & BIT(30)));
		}
	}
	pr_notice("AXE STFE mode=%x errors=%x in=%u sync_errors=%u pushed=%u\n",
		  readl(s + 0xc24), readl(s + 0xc08), readl(t->regs + 0x44d0),
		  readl(t->regs + 0x44d4), readl(t->regs + 0x44d8));
	if (readl(s + 0xc24) != 15 || readl(s + 0xc08) ||
	    readl(t->regs + 0x44d4))
		ret = -EIO;
	for (ch = 0; ch < 4; ch++) {
		u32 wp = readl(nodes + 32 * ch + 8);
		u32 rp = readl(t->regs + 0x18c0 + 4 * ch);

		pr_notice("AXE STFE ch=%d base=%08x wp=%08x rp=%08x\n",
			  ch, (u32)bus[ch], wp, rp);
		if (wp - bus[ch] >= TP_INPUT || rp - bus[ch] >= TP_INPUT ||
		    (rp - bus[ch]) % TP_STRIDE ||
		    readl(s + 0xe00 + 4 * ch) != TP_RECORDS ||
		    readl(s + 0xe40 + 4 * ch) > TP_RECORDS)
			ret = -EIO;
	}
	for (ch = 0; ch < 4; ch++) {
		if (axe_idle(s, ch))
			ret = -ETIMEDOUT;
		writel(readl(s + 0xc24) & ~BIT(ch), s + 0xc24);
		stopped_wp[ch] = readl(nodes + 32 * ch + 8);
	}
	msleep(10);
	if (!stfe_idle(s))
		ret = -EBUSY;
	for (ch = 0; ch < 4; ch++)
		if (readl(nodes + 32 * ch + 8) != stopped_wp[ch])
			ret = -EIO;
	for (ch = 0; ch < 4; ch++) {
		int stop = tp_live(t, irq, ch, 0);

		if (stop)
			return stop;
	}
	/* All four STOPs acknowledged. No new packets may be produced. */
	if (!stfe_idle(s))
		return -EBUSY;
	for (ch = 0; ch < 4; ch++) {
		int drain = drain_channel(st, t->regs, ch, true);

		if (drain) {
			pr_err("AXE drain failed ch=%d rc=%d\n", ch, drain);
			return drain;
		}
	}
	for (ch = 0; ch < 4; ch++)
		if (stopped_wp[ch] - bus[ch] >= TP_INPUT ||
		    readl(nodes + 32 * ch + 8) != stopped_wp[ch])
			return -EIO;
cleanup:
	if (!stfe_idle(s))
		return -EBUSY;
	for (ch = 0; ch < published; ch++) {
		void __iomem *base = s + 0x800 + 4 * ch;
		void __iomem *setup = s + 0x40 * ch + 0xc;

		writel(0, setup);
		if (readl(setup))
			return -EIO;
		writel(st->saved_base[ch], base);
		if (readl(base) != st->saved_base[ch])
			return -EIO;
	}
	for (ch = 0; ch < 4; ch++) {
		writel(0, s + 0xe00 + 4 * ch);
		writel(0, s + 0xe40 + 4 * ch);
		if (readl(s + 0xe00 + 4 * ch) || readl(s + 0xe40 + 4 * ch))
			return -EIO;
	}
	for (j = 0; j < 128; j += 4) {
		writel(0, nodes + j);
		if (readl(nodes + j))
			return -EIO;
	}
	st->unsafe = false;
	pr_notice("AXE STFE idle, nodes cleared rc=%d\n", ret);
	return ret;
}

/* Paired IDL4K dumps: only the changed BANK2 pad fields for PIO10..12. */
static const struct {
	unsigned int reg;
	u32 before;
	u32 vendor;
} pad_config[] = {
	{ 17, 0x0068c000, 0x0000c000 },
	{ 42, 0, 0x00000800 },
	{ 43, 0, 0x0000f708 },
	{ 44, 0, 0x00002100 },
	{ 45, 0, 0x0000de21 },
	{ 46, 0, 0x00000400 },
	{ 47, 0, 0x00000b04 },
	{ 10, 0x02222222, 0x11111111 },
	{ 11, 0, 0x11111111 },
	{ 12, 0, 0x00001111 },
};

static int tp_inputs(struct tp_test *t, int irq, const dma_addr_t *bus,
			    struct stfe_test *st)
{
	static const u8 offsets[] = { 0, 4, 8, 0x14, 0x18 };
	struct {
		void __iomem *reg;
		u32 old, val;
	} cfg[ARRAY_SIZE(pad_config) + 4 * ARRAY_SIZE(offsets)];
	void __iomem *pads;
	int i, ch, n = 0, done = 0, ret = 0;

	if (!stfe_idle(st->s))
		return -EBUSY;
	pads = ioremap(0xfda50000, 0xfc);
	if (!pads)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(pad_config); i++) {
		cfg[n].reg = pads + 4 * pad_config[i].reg;
		cfg[n].old = readl(cfg[n].reg);
		cfg[n].val = pad_config[i].vendor;
		if (cfg[n].old != pad_config[i].before) {
			pr_err("AXE STFE CFG%d=%08x expected=%08x, no pad writes\n",
			       pad_config[i].reg, cfg[n].old, pad_config[i].before);
			ret = -EBUSY;
		}
		n++;
	}
	if (ret)
		goto out;
	for (ch = 0; ch < 4; ch++) {
		u32 fifo = 0x180 + 0x3c0 * ch;
		u32 val[] = { 0x1f, 0x4733, (ch << 16) | 1, fifo, fifo + 0x3bf };

		for (i = 0; i < ARRAY_SIZE(offsets); i++) {
			cfg[n].reg = st->s + ch * 0x40 + offsets[i];
			cfg[n].old = readl(cfg[n].reg);
			cfg[n++].val = val[i];
		}
	}
	for (i = 0; i < n; i++) {
		if (readl(cfg[i].reg) != cfg[i].old) {
			ret = -EBUSY;
			goto restore;
		}
		writel(cfg[i].val, cfg[i].reg);
		done++;
		if (readl(cfg[i].reg) != cfg[i].val) {
			pr_err("AXE STFE config[%d] readback=%08x expected=%08x\n",
			       i, readl(cfg[i].reg), cfg[i].val);
			ret = -EIO;
			goto restore;
		}
	}
	pr_notice("AXE STFE pads and FIFOs verified\n");
	ret = tp_cycle(t, irq, bus, st, true);
	if (st->unsafe) {
		pr_err("AXE STFE uncertain shutdown, retaining configuration\n");
		goto out;
	}
restore:
	while (done) {
		i = --done;
		writel(cfg[i].old, cfg[i].reg);
		if (readl(cfg[i].reg) != cfg[i].old) {
			pr_err("AXE STFE restore[%d] failed\n", i);
			ret = -EIO;
		}
	}
	pr_notice("AXE STFE restore complete rc=%d\n", ret);
out:
	iounmap(pads);
	return ret;
}

static int tp_quad(struct tp_test *t, int irq, const dma_addr_t *bus,
			  struct stfe_test *st)
{
	void __iomem *r = t->regs;
	int ch, ret;

	if (readl(r + 0x54) != 0x45e8 || readl(r + 0x60) != 0x44a0 ||
	    readl(r + 0x38) != 32 || readl(r + 0x94) != 0x18c0)
		return -EINVAL;
	for (ch = 0; ch < 4; ch++) {
		ret = tp_bind(r, ch, st->out_bus[ch]);
		if (ret) {
			pr_err("AXE LIVE bind failed ch=%d\n", ch);
			return ret;
		}
	}
	pr_notice("AXE LIVE bindings 4/4, inputs disabled\n");
	if (ring_pending(0, 0, 1, 188, 2) != -EAGAIN ||
	    ring_pending(0, 0, 1, 0, 1) != -EAGAIN ||
	    ring_pending(0, 0, OUT_PACKETS, 0, OUT_PACKETS) != -EOVERFLOW ||
	    ring_pending(0xffffffff, TP_OUTPUT - 188, 0, 0, 0) != 1)
		return -EINVAL;
	pr_notice("AXE ring snapshot checks OK\n");
	mutex_lock(&sec_lock);
	gated = sec_enabled;
	mutex_unlock(&sec_lock);
	mutex_lock(&delivery_lock);
	memset(flow, 0, sizeof(flow));
	memset(cc_totals, 0, sizeof(cc_totals));
	memset(run_stats, 0, sizeof(run_stats));
	mutex_unlock(&delivery_lock);
	for (ch = 0; ch < 4; ch++)
		for (int i = 0; i < PID_SLOTS; i++)
			applied[ch][i] = PID_UNUSED;
	mutex_lock(&pid_lock);
	memset(pat_state, 0, sizeof(pat_state));
	memset(cc_index, 0, sizeof(cc_index));
	memset(bad_ts, 0, sizeof(bad_ts));
	last_push_failures = 0;
	live_regs = r;
	service_rc = 0;
	mutex_unlock(&pid_lock);
	complete(&started);
	if (gated)
		pr_notice("AXE gate waiting for lock and feed\n");
	if (!gated || wait_for_feed()) {
		ret = tp_inputs(t, irq, bus, st);
		if (!ret && t->acks != 10)
			ret = -EIO;
	} else {
		pr_notice("AXE gate stopped before DMA\n");
		ret = 0;
	}
	mutex_lock(&pid_lock);
	last_push_failures = readl(r + TP_PUSH_FAILURES);
	pr_notice("AXE pipeline push_failures=%u pulled=%u\n",
		  last_push_failures, readl(r + 0x44e0));
	live_regs = NULL;
	mutex_unlock(&pid_lock);
	return ret;
}

static int xp70_test(const dma_addr_t *bus, bool *retain,
			    struct stfe_test *st)
{
	const unsigned long base = 0xfd600000, size = 0x2f000;
	struct tp_test t = {};
	int ret, irq, reset;

	if (!request_mem_region(base, size, "idl4k-xp70-test"))
		return -EBUSY;
	t.regs = ioremap(base, size);
	ret = -ENOMEM;
	if (!t.regs)
		goto release;
	irq = idl4k_tp_irq();
	ret = -ENODEV;
	if (!irq)
		goto unmap;
	init_completion(&t.ack);
	ret = request_irq(irq, tp_interrupt, IRQF_NO_AUTOEN | IRQF_NO_THREAD,
			  "axe-xp70", &t);
	if (ret)
		goto dispose;
	pr_notice("AXE XP70 ILC77 irq=%d issuing reset\n", irq);
	ret = tp_reset(t.regs);
	if (!ret) {
		pr_notice("AXE XP70 reset OK, loading\n");
		ret = tp_boot(&t, irq);
		if (!ret) {
			*retain = true;
			ret = tp_quad(&t, irq, bus, st);
		}
		writel(0, t.regs + TP_MASK);
		if (!ret) {
			ret = axe_powerdown(t.regs + TP_CTRL);
			pr_notice("AXE powerdown rc=%d\n", ret);
		}
		/* Even on timeout do not restart a producer during teardown. */
		reset = tp_reset(t.regs);
		if (!reset)
			*retain = false;
		pr_notice("AXE XP70 acks=%u debug=%u test_rc=%d final_reset=%d\n",
			  t.acks, t.debug, ret, reset);
		if (reset)
			ret = reset;
	}
	if (ret)
		pr_err("AXE XP70 failed rc=%d; cold power cycle required\n", ret);
	free_irq(irq, &t);
dispose:
	irq_dispose_mapping(irq);
unmap:
	iounmap(t.regs);
release:
	release_mem_region(base, size);
	return ret;
}

/* Only inspected after kthread_stop joins the worker. */
static bool probe_read_only;

static int transport_probe(bool *read_only)
{
	const unsigned long ckga = 0xfdab8000, stfe = 0xfda40000;
	const unsigned long nodes = 0xfea00000;
	struct stfe_test st = {};
	void __iomem *a, *s;
	u32 dma, tp, clocks;
	bool idle;
	int i;

	pr_notice("AXE TS read-only CKGA1 probe\n");
	if (!request_mem_region(ckga, 0x1000, "axe-ckga1"))
		return -EBUSY;
	a = ioremap(ckga, 0x1000);
	if (!a) {
		release_mem_region(ckga, 0x1000);
		return -ENOMEM;
	}
	dma = transport_clock(a, 9);
	tp = transport_clock(a, 14);
	pr_notice("AXE TS pll0=%08x pll1=%08x power=%08x mux=%08x\n",
		  readl(a), readl(a + 4), readl(a + 0x10), readl(a + 0x14));
	pr_notice("AXE TS DMA_kHz=%u TP_kHz=%u\n", dma, tp);
	iounmap(a);
	release_mem_region(ckga, 0x1000);
	if (dma != 200000) {
		pr_notice("AXE STFE skipped: unexpected DMA clock\n");
		return -EINVAL;
	}
	pr_notice("AXE STFE read-only probe\n");
	if (!request_mem_region(stfe, 0x1000, "axe-stfe"))
		return -EBUSY;
	s = ioremap(stfe, 0x1000);
	if (!s) {
		release_mem_region(stfe, 0x1000);
		return -ENOMEM;
	}
	clocks = readl(s + 0xa0c);
	idle = (clocks & 15) == 15 && !readl(s + 0xa08) &&
	       readl(s + 0xc1c) == 0xfff && !readl(s + 0xc24) &&
	       !readl(s + 0xc40) && !readl(s + 0xc08);
	pr_notice("AXE STFE route=%08x clocks=%08x idle=%08x mode=%08x ptr=%08x errors=%08x\n",
		  readl(s + 0xa08), clocks, readl(s + 0xc1c),
		  readl(s + 0xc24), readl(s + 0xc40), readl(s + 0xc08));
	for (i = 0; i < 4; i++) {
		void __iomem *ib = s + i * 0x40;

		if (!(clocks & BIT(i)))
			continue;
		if (readl(ib + 0x30) || readl(ib + 0x0c) ||
		    readl(ib + 0x10) != 188 || readl(s + 0xe00 + 4 * i) ||
		    readl(s + 0xe40 + 4 * i) || readl(s + 0xe80 + 4 * i) != 4)
			idle = false;
		pr_notice("AXE STFE IB%d sys=%08x pid=%08x len=%u size=%u lev=%u thres=%u\n",
			  i, readl(ib + 0x30), readl(ib + 0x0c), readl(ib + 0x10),
			  readl(s + 0xe00 + 4 * i), readl(s + 0xe40 + 4 * i),
			  readl(s + 0xe80 + 4 * i));
	}
	pr_notice("AXE STFE snapshot complete\n");
	i = -EBUSY;
	if (!idle || tp != 330000) {
		pr_err("AXE XP70 skipped: unexpected STFE state or clock\n");
		goto out;
	}
	if (!request_mem_region(nodes, 128, "idl4k-nodes"))
		goto out;
	st.s = s;
	st.nodes = ioremap(nodes, 128);
	i = -ENOMEM;
	if (st.nodes) {
		*read_only = false;
		i = quad_test(&st);
		iounmap(st.nodes);
	}
	if (!st.unsafe)
		release_mem_region(nodes, 128);
out:
	iounmap(s);
	if (!st.unsafe)
		release_mem_region(stfe, 0x1000);
	pr_notice("AXE LIVE quad result rc=%d\n", i);
	return i;
}
static int transport_worker(void *unused)
{
	int ret;

	probe_read_only = true;
	ret = transport_probe(&probe_read_only);

	WRITE_ONCE(service_rc, ret);
	complete_all(&started);
	/* Keep task ownership until the controller joins even on early error. */
	while (!kthread_should_stop())
		msleep_interruptible(100);
	return ret;
}

static int service_show(struct seq_file *m, void *unused)
{
	unsigned int active = 0;

	mutex_lock(&pid_lock);
	for (int ch = 0; ch < 4; ch++)
		for (int i = 0; i < PID_SLOTS; i++)
			active += !!filters[ch][i].refs;
	seq_printf(m, "%u %d %u %u %u %u %u\n", !!live_regs, READ_ONCE(service_rc),
		   active, adds, removes, READ_ONCE(polls), READ_ONCE(fixes));
	mutex_unlock(&pid_lock);
	return 0;
}

static int service_open(struct inode *inode, struct file *file)
{
	return single_open(file, service_show, NULL);
}

static ssize_t service_write(struct file *file, const char __user *buf,
			     size_t len, loff_t *pos)
{
	char cmd;
	int ret = 0;

	if (!len || len > 2 || get_user(cmd, buf) || (cmd != '0' && cmd != '1'))
		return -EINVAL;
	mutex_lock(&service_lock);
	if (cmd == '1') {
		if (worker || READ_ONCE(service_rc)) {
			ret = -EBUSY;
			goto out;
		}
		mutex_lock(&pid_lock);
		if (memory_users || requested_adapters()) {
			mutex_unlock(&pid_lock);
			ret = -EBUSY;
			goto out;
		}
		transport_reserved = true;
		adds = removes = polls = fixes = 0;
		mutex_unlock(&pid_lock);
		reinit_completion(&started);
		/* Proc writes alone do not pin the worker's module. */
		if (!try_module_get(THIS_MODULE)) {
			ret = -ENODEV;
			goto release;
		}
		worker = kthread_run(transport_worker, NULL, "axe-dvb-xp70");
		if (IS_ERR(worker)) {
			module_put(THIS_MODULE);
			ret = PTR_ERR(worker);
			worker = NULL;
			goto release;
		}
		wait_for_completion(&started);
		ret = READ_ONCE(service_rc);
		if (!ret)
			goto out;
	} else if (worker) {
		mutex_lock(&pid_lock);
		if (requested_adapters()) {
			mutex_unlock(&pid_lock);
			ret = -EBUSY;
			goto out;
		}
		/* Close admission atomically with the last-owner check. */
		live_regs = NULL;
		mutex_unlock(&pid_lock);
	}
	if (worker) {
		ret = kthread_stop(worker);
		worker = NULL;
		if (ret && !probe_read_only) {
			pr_err("AXE transport failed; keeping module until cold restart\n");
			goto out;
		}
		WRITE_ONCE(service_rc, 0);
		module_put(THIS_MODULE);
	} else {
		ret = READ_ONCE(service_rc);
		goto out;
	}
release:
	mutex_lock(&pid_lock);
	transport_reserved = false;
	mutex_unlock(&pid_lock);
out:
	mutex_unlock(&service_lock);
	return ret ? ret : (ssize_t)len;
}

static const struct proc_ops service_ops = {
	.proc_open = service_open,
	.proc_read = seq_read,
	.proc_release = single_release,
	.proc_write = service_write,
};
