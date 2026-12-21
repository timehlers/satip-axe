/* SPDX-License-Identifier: GPL-2.0 */
/* SCR/JESS share one connector. Conventional cables each have their own SEC path. */
#include "lnbh24.h"

static struct dvb_frontend supply[4];
static const u8 lnb_addr[] = { 0x08, 0x0a, 0x09, 0x0b };
static u8 direct_volts[4], high_band;
static bool plane_pm;
/* One four-adapter nibble per step: voltage, tone, committed,
 * uncommitted, mini. Only a successful retry clears its own step. */
static u32 direct_failed;
static bool scr_off_pending;
static bool scr_per_fe;
static int scr_owner = -1;
static u8 requested_volts[4], requested_high;
static int (*init_orig)(struct dvb_frontend *);
static bool sec_enabled, sec_jess;
/* Worker must not block draining other tuners on a long demod search. */
static u8 stream_locks;
static u32 tune_epoch[4];
/* Serialize command boundaries with delivery, not with demod search. */
static DEFINE_MUTEX(delivery_lock);
static u8 slots[4], commanded, locked;
static unsigned int sent;
static unsigned int send_errors;
static unsigned int b0_completions;
static int last_send_rc, last_send_adapter = -1;
module_param_named(sec_send_errors, send_errors, uint, 0444);
module_param_named(sec_b0_completions, b0_completions, uint, 0444);
module_param_named(sec_last_adapter, last_send_adapter, int, 0444);
module_param_named(sec_last_send_rc, last_send_rc, int, 0444);
/* Only a successful search qualifies a command for status-only recovery. */
static struct dvb_diseqc_master_cmd current_cmd[4];
static u8 searched;
static int sec_error;
static enum fe_sec_voltage volts = SEC_VOLTAGE_OFF;
static enum dvbfe_search (*search_orig)(struct dvb_frontend *);
static int (*status_orig)(struct dvb_frontend *, enum fe_status *);
static int (*tone_orig)(struct dvb_frontend *, enum fe_sec_tone_mode);

static int sec_index(struct dvb_frontend *fe)
{
	struct nim_chip *chip = fe->tuner_priv;
	int i = chip->index * 2;

	return i + (fe != frontends[i]);
}

static void direct_mute(int i)
{
	commanded &= ~BIT(i);
	searched &= ~BIT(i);
	locked &= ~BIT(i);
	WRITE_ONCE(stream_locks, commanded & locked);
}

static int direct_voltage(int i, enum fe_sec_voltage v)
{
	int ret;
	u8 level = v == SEC_VOLTAGE_OFF ? 0 : v == SEC_VOLTAGE_13 ? 13 : 18;

	/* In Quattro the connector number is NOT the receiving frontend. */
	if (!sec_quattro && (!level || direct_volts[i] != level))
		direct_mute(i);
	/* Supply OFF does not issue a demod tone command. */
	ret = supply[i].ops.set_voltage(&supply[i], v);
	if (ret) {
		if (!sec_quattro)
			direct_mute(i);
		direct_failed |= BIT(i);
		sec_error = ret;
		if (supply[i].ops.set_voltage(&supply[i], SEC_VOLTAGE_OFF))
			return ret;
		level = 0;
		v = SEC_VOLTAGE_OFF;
	} else {
		direct_failed &= ~BIT(i);
	}
	direct_volts[i] = level;
	if (i == 0)
		volts = v;
	return ret;
}

static int sec_power(enum fe_sec_voltage v)
{
	int ret = supply[scr_master].ops.set_voltage(&supply[scr_master], v);

	if (!ret)
		volts = v;
	if (v == SEC_VOLTAGE_OFF || ret) {
		commanded = locked = searched = 0;
		memset(current_cmd, 0, sizeof(current_cmd));
	}
	WRITE_ONCE(stream_locks, commanded & locked);
	return ret;
}

static int rx_power(int i, bool sleep);

static int direct_off(unsigned int mask)
{
	int ret = 0;

	for (int i = 0; i < 4; i++) {
		int rc;

		if (!(mask & BIT(i)))
			continue;
		if ((high_band & BIT(i)) || (direct_failed & BIT(i + 4))) {
			rc = tone_orig(frontends[i], SEC_TONE_OFF);
			if (!rc) {
				high_band &= ~BIT(i);
				direct_failed &= ~BIT(i + 4);
			} else {
				direct_failed |= BIT(i + 4);
				ret = rc;
			}
		}
		if (direct_volts[i] || (direct_failed & BIT(i))) {
			rc = direct_voltage(i, SEC_VOLTAGE_OFF);
			ret = ret ?: rc;
		}
	}
	if (ret)
		sec_error = ret;
	return ret;
}

/* The matrix can route any of the four physical planes to any receiver. */
static u8 plane_users(int plane)
{
	u8 users = 0;

	for (int i = 0; i < 4; i++) {
		int shift = i & 1 ? 0 : 2;

		if ((commanded & BIT(i)) && ((rf_pair[i / 2] >> shift) & 3) == plane)
			users |= BIT(i);
	}
	return users;
}

static int quattro_update(void)
{
	u8 unused = 0;
	bool started = false;

	for (int i = 0; i < 4; i++) {
		int ret;

		if (plane_pm && !plane_users(i)) {
			unused |= BIT(i);
			continue;
		}
		if (direct_volts[i] && !(direct_failed & (0x11 << i)))
			continue;
		ret = direct_voltage(i, i & 1 ? SEC_VOLTAGE_13 : SEC_VOLTAGE_18);
		if (!ret) {
			ret = tone_orig(frontends[i], i < 2 ? SEC_TONE_ON : SEC_TONE_OFF);
			if (ret)
				direct_failed |= BIT(i + 4);
			else {
				direct_failed &= ~BIT(i + 4);
				if (i < 2)
					high_band |= BIT(i);
			}
		}
		if (ret) {
			direct_off(plane_pm ? BIT(i) : 0xf);
			return ret;
		}
		started = true;
	}
	if (plane_pm && started)
		msleep(100);
	return direct_off(unused);
}

static int idle_closed(int i)
{
	lockdep_assert_held(&sec_lock);
	opened &= ~BIT(i);
	if (!sec_enabled)
		return 0;
	direct_mute(i);
	if (scr_per_fe) {
		memset(&current_cmd[i], 0, sizeof(current_cmd[i]));
		if (scr_owner != i && scr_owner >= 0)
			return 0;
		scr_owner = -1;
		if (!opened && volts != SEC_VOLTAGE_OFF)
			return sec_power(SEC_VOLTAGE_OFF);
		return volts == SEC_VOLTAGE_18 ? sec_power(SEC_VOLTAGE_13) : 0;
	}
	if (sec_direct) {
		requested_high &= ~BIT(i);
		requested_volts[i] = 0;
		/* End the switch session, but retain an uncertain supply fault. */
		direct_failed &= ~(0x11100U << i);
		if (!sec_quattro) {
			int ret = direct_off(BIT(i));

			if (ret)
				return ret;
		}
		if (!idle_pm)
			return 0;
		if (!opened)
			return sec_quattro ? direct_off(0xf) : 0;
		if (plane_pm) {
			int ret = quattro_update();

			if (ret)
				return ret;
		}
		return rx_power(i, true);
	}
	memset(&current_cmd[i], 0, sizeof(current_cmd[i]));
	if (i == scr_master)
		scr_off_pending = false;
	if ((!opened || (scr_off_pending && opened == BIT(scr_master))) &&
	    volts != SEC_VOLTAGE_OFF) {
		scr_off_pending = false;
		return sec_power(SEC_VOLTAGE_OFF);
	}
	return 0;
}

static int sec_voltage(struct dvb_frontend *fe, enum fe_sec_voltage v)
{
	int i = sec_index(fe), ret;

	if (v != SEC_VOLTAGE_OFF && v != SEC_VOLTAGE_13 && v != SEC_VOLTAGE_18)
		return -EINVAL;
	mutex_lock(&sec_lock);
	if (sec_enabled && sec_direct) {
		if (sec_quattro) {
			u8 level = v == SEC_VOLTAGE_OFF ? 0 : v == SEC_VOLTAGE_13 ? 13 : 18;

			if (!level || requested_volts[i] != level)
				direct_mute(i);
			requested_volts[i] = level;
			ret = !level && plane_pm ? quattro_update() : 0;
			mutex_unlock(&sec_lock);
			return ret;
		}
		ret = direct_voltage(i, v);
		pr_notice("AXE SEC voltage adapter=%d volts=%u rc=%d\n",
			  i, direct_volts[i], ret);
		mutex_unlock(&sec_lock);
		return ret;
	}
	if (sec_enabled && scr_per_fe) {
		/* Separate ioctls form one transaction. Never lower a peer's
		 * supply between its 18 V request and its return to 13 V. */
		if (v == SEC_VOLTAGE_OFF) {
			direct_mute(i);
			memset(&current_cmd[i], 0, sizeof(current_cmd[i]));
		}
		if (scr_owner >= 0 && scr_owner != i) {
			mutex_unlock(&sec_lock);
			return v == SEC_VOLTAGE_OFF ? 0 : -EBUSY;
		}
		if (v == SEC_VOLTAGE_OFF && (opened & ~BIT(i)) &&
		    volts != SEC_VOLTAGE_OFF)
			v = SEC_VOLTAGE_13;
		ret = v == volts ? 0 : sec_power(v);
		scr_owner = !ret && v == SEC_VOLTAGE_18 ? i : -1;
		if (ret)
			sec_error = ret;
		mutex_unlock(&sec_lock);
		return ret;
	}
	if (i != scr_master) {
		mutex_unlock(&sec_lock);
		return v == SEC_VOLTAGE_OFF ? 0 : -EACCES;
	}
	/* DVB core powers down the master before calling sleep. Keep the shared
	 * supply at 13 V until the last other frontend has closed. */
	scr_off_pending = sec_enabled && v == SEC_VOLTAGE_OFF &&
			  (opened & ~BIT(scr_master)) && volts != SEC_VOLTAGE_OFF;
	if (scr_off_pending) {
		direct_mute(i);
		memset(&current_cmd[i], 0, sizeof(current_cmd[i]));
		if (volts == SEC_VOLTAGE_13) {
			mutex_unlock(&sec_lock);
			return 0;
		}
		v = SEC_VOLTAGE_13;
	}
	ret = sec_enabled ? sec_power(v) : (v == SEC_VOLTAGE_OFF ? 0 : -EACCES);
	if (ret && sec_enabled) {
		sec_error = ret;
		sec_power(SEC_VOLTAGE_OFF);
	}
	mutex_unlock(&sec_lock);
	return ret;
}

static int sec_tone(struct dvb_frontend *fe, enum fe_sec_tone_mode tone)
{
	int ret;

	if (tone != SEC_TONE_ON && tone != SEC_TONE_OFF)
		return -EINVAL;
	mutex_lock(&sec_lock);
	if (sec_enabled && sec_direct) {
		int i = sec_index(fe);
		u8 band = sec_quattro ? requested_high : high_band;

		if (!!(band & BIT(i)) != (tone == SEC_TONE_ON))
			direct_mute(i);
		if (sec_quattro) {
			requested_high &= ~BIT(i);
			if (tone == SEC_TONE_ON)
				requested_high |= BIT(i);
			mutex_unlock(&sec_lock);
			return 0;
		}
		ret = tone_orig(fe, tone);
		if (ret) {
			direct_mute(i);
			direct_failed |= BIT(i + 4);
			sec_error = ret;
		} else {
			direct_failed &= ~BIT(i + 4);
			high_band &= ~BIT(i);
			if (tone == SEC_TONE_ON)
				high_band |= BIT(i);
		}
		pr_notice("AXE SEC tone adapter=%d high=%d rc=%d\n",
			  i, tone == SEC_TONE_ON, ret);
	} else if (tone != SEC_TONE_OFF) {
		ret = -EOPNOTSUPP;
	} else {
		ret = scr_per_fe || sec_index(fe) != scr_master ? 0 : tone_orig(fe, tone);
	}
	mutex_unlock(&sec_lock);
	return ret;
}

static int sec_write(u8 addr, u16 reg, const u8 *buf, int n)
{
	u8 data[5] = { reg >> 8, reg & 255 };
	struct i2c_msg msg = { .addr = addr, .buf = data, .len = n + 2 };
	int ret;

	if (n < 1 || n > 3)
		return -EINVAL;
	memcpy(data + 2, buf, n);
	ret = i2c_transfer(tuners[0].bus, &msg, 1);
	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

#include "idl4k-idle.h"

/* Preserve SEC, shared FEC/TS, and the other path's clock bits.
 * The SCR master may remain open long after its own stream ends. */
static u8 parked;
module_param_named(parked_mask, parked, byte, 0444);
static u8 saved_path[4][3];

/* Original STV0900 order: stop both clocks before SYNTCTRL standby;
 * wake the synthesizer first. Preserve bits not owned by idle PM. */
static u8 shared_clk[2][2], saved_synt[2];

static int clock_write_checked(u8 addr, u16 reg, u8 *buf, int len)
{
	int ret = sec_write(addr, reg, buf, len);

	for (int n = 0; !ret && n < len; n++) {
		u8 check;

		ret = nim_read(tuners[0].bus, addr, reg + n, &check);
		if (!ret && check != buf[n])
			ret = -EIO;
	}
	return ret;
}

static int path_clocks(int i, bool sleep)
{
	const u8 mask[] = { i & 1 ? 0x48 : 0x22, i & 1 ? 0x14 : 0x0a };
	const u8 shared[] = { 0x10, 0x01 };
	int c = i / 2, ret;
	/* Fixed high-band tones must survive use of the other demod. */
	bool pair = (parked & BIT(i ^ 1)) && !(sec_quattro && !c);
	u8 addr = 0x68 + c, clk[2], old[2], synt = 0, prev = 0;

	lockdep_assert_held(&sec_lock);
	if (pair && sleep && (commanded & (3 << (2 * c))))
		return -EBUSY;
	for (int n = 0; n < 2; n++) {
		ret = nim_read(tuners[0].bus, addr, R0900_STOPCLK1 + n, &old[n]);
		if (ret)
			return ret;
		if (sleep)
			saved_path[i][n] = old[n] & mask[n];
		clk[n] = (old[n] & ~mask[n]) | (sleep ? mask[n] : saved_path[i][n]);
		if (pair) {
			if (sleep)
				shared_clk[c][n] = old[n] & shared[n];
			clk[n] = (clk[n] & ~shared[n]) | (sleep ? shared[n] : shared_clk[c][n]);
		}
	}
	if (pair) {
		ret = nim_read(tuners[0].bus, addr, R0900_SYNTCTRL, &prev);
		if (ret)
			return ret;
		if (sleep)
			saved_synt[c] = prev & 0x80;
		synt = (prev & 0x7f) | (sleep ? 0x80 : saved_synt[c]);
	}
	if (pair && !sleep) {
		ret = clock_write_checked(addr, R0900_SYNTCTRL, &synt, 1);
		msleep(20);
		if (ret)
			goto rollback;
	}
	ret = clock_write_checked(addr, R0900_STOPCLK1, clk, 2);
	if (!ret && pair && sleep)
		ret = clock_write_checked(addr, R0900_SYNTCTRL, &synt, 1);
	if (!ret) {
		if (pair)
			pr_debug("AXE idle demod=%02x sleep=%d clocks=%02x/%02x synt=%02x\n",
				  addr, sleep, clk[0], clk[1], synt);
		return 0;
	}
rollback:
	if (pair && sleep) {
		clock_write_checked(addr, R0900_SYNTCTRL, &prev, 1);
		msleep(20);
	}
	clock_write_checked(addr, R0900_STOPCLK1, old, 2);
	if (pair && !sleep)
		clock_write_checked(addr, R0900_SYNTCTRL, &prev, 1);
	return ret;
}

static int rx_power(int i, bool sleep)
{
	u16 reg[] = { i & 1 ? R0900_TSTTNR3 : R0900_TSTTNR1,
		      R0900_STOPCLK1, R0900_STOPCLK2 };
	u8 mask[] = { 2, i & 1 ? 0x48 : 0x22, i & 1 ? 0x14 : 0x0a };
	u8 addr = 0x68 + i / 2, v, check;
	int ret;

	lockdep_assert_held(&sec_lock);
	if (!!(parked & BIT(i)) == sleep)
		return 0;
	if (!scr_per_fe) {
		if (path_clocks(i, sleep))
			goto fail;
		goto done;
	}
	for (int n = 0; n < 3; n++) {
		int j = sleep ? n : 2 - n;
		ret = nim_read(tuners[0].bus, addr, reg[j], &v);
		if (ret)
			goto fail;
		if (sleep)
			saved_path[i][j] = v & mask[j];
		v = (v & ~mask[j]) | (sleep ? (j ? mask[j] : 0) : saved_path[i][j]);
		ret = sec_write(addr, reg[j], &v, 1);
		if (!ret)
			ret = nim_read(tuners[0].bus, addr, reg[j], &check);
		if (ret || (check & mask[j]) != (v & mask[j]))
			goto fail;
	}
done:
	parked ^= BIT(i);
	pr_notice("AXE idle rx=%d park=%d mask=%x\n", i, sleep, parked);
	return 0;
fail:
	idle_fault = true;
	pr_err("AXE idle rx=%d park=%d failed\n", i, sleep);
	return -EIO;
}

static int park_rx(int i)
{
	struct nim_chip *chip = &tuners[i / 2];
	int p = i & 1, ret = 0;

	if (!sec_enabled || sec_direct || !idle_pm || asleep || idle_fault)
		return -EACCES;
	direct_mute(i);
	memset(&current_cmd[i], 0, sizeof(current_cmd[i]));
	mutex_lock(&nim_lock);
	if (chip->active & BIT(p)) {
		chip->active &= ~BIT(p);
		chip->khz[p] = chip->bw[p] = 0;
		ret = tuner_access(chip, p, 0, 0);
		if (ret)
			idle_fault = true;
	}
	mutex_unlock(&nim_lock);
	if (ret)
		return ret;
	return rx_power(i, true);
}

/* Equivalent to the legacy NOREPSTART sequence: STOP between writes,
 * with no other I2C client allowed to observe FIFO addressing mode. */
static int sec_burst(int adapter, const u8 *bytes, u8 len, u8 mode)
{
	struct i2c_adapter *bus = tuners[0].bus;
	int port = sec_direct ? adapter : scr_master;
	u8 addr = 0x68 + port / 2;
	u16 control = port & 1 ? R0900_P2_DISTXCTL : R0900_P1_DISTXCTL;
	u16 status = port & 1 ? R0900_P2_DISTXSTATUS : R0900_P1_DISTXSTATUS;
	u8 select[] = { 0xf1, 0x29, 9 }, restore[] = { 0xf1, 0x29, 8 };
	u8 fifo[7] = { 0xf1, port & 1 ? 0x97 : 0xa7 };
	struct i2c_msg msg[] = {
		{ .addr = addr, .buf = select, .len = sizeof(select) },
		{ .addr = addr, .buf = fifo, .len = 2 + len },
		{ .addr = addr, .buf = restore, .len = sizeof(restore) },
	};
	u8 cfg = 0, tx = 0, ctl = 0;
	u8 before, samples[20];
	const char *step = "cfg-before";
	const u8 mask = (F0900_P1_DISTX_MODE | F0900_P1_DISEQC_RESET) & 255;
	int ret, back, select_rc, fifo_rc = 0, polls = 0;

	ret = nim_read(bus, addr, R0900_I2CCFG, &cfg);
	if (ret || cfg != 8)
		goto failed;
	step = "ctl-read";
	ret = nim_read(bus, addr, control, &ctl);
	if (ret)
		goto failed;
	if ((ctl & mask) != mode) {
		ctl = (ctl & ~mask) | mode;
		step = "ctl-write";
		ret = sec_write(addr, control, &ctl, 1);
		if (ret)
			goto failed;
		step = "ctl-verify";
		ret = nim_read(bus, addr, control, &ctl);
		if (ret || (ctl & mask) != mode)
			goto failed;
	}
	step = "tx-before";
	for (int n = 0; ; n++) {
		ret = nim_read(bus, addr, status, &before);
		if (ret)
			goto failed;
		if (!(before & (F0900_P1_FIFO_FULL | F0900_P1_TXFIFO_BYTES)))
			break;
		if (n == 20) {
			tx = before;
			ret = -ETIMEDOUT;
			goto failed;
		}
		msleep(5);
	}
	memcpy(fifo + 2, bytes, len);
	i2c_lock_bus(bus, I2C_LOCK_SEGMENT);
	select_rc = __i2c_transfer(bus, &msg[0], 1);
	if (select_rc == 1)
		fifo_rc = __i2c_transfer(bus, &msg[1], 1);
	/* Retry only the shared bus configuration, never the frame. */
	for (int n = 0; n < 3; n++) {
		back = __i2c_transfer(bus, &msg[2], 1);
		if (back == 1)
			break;
	}
	i2c_unlock_bus(bus, I2C_LOCK_SEGMENT);
	if (back != 1 || select_rc != 1 || fifo_rc != 1) {
		pr_warn("AXE SEC burst adapter=%d select=%d fifo=%d restore=%d\n",
			adapter, select_rc, fifo_rc, back);
		return -EIO;
	}
	step = "cfg-after";
	ret = nim_read(bus, addr, R0900_I2CCFG, &cfg);
	if (ret || cfg != 8)
		goto failed;
	while (polls < ARRAY_SIZE(samples)) {
		msleep(5);
		ret = nim_read(bus, addr, status, &tx);
		if (ret) {
			step = "tx-read";
			goto failed;
		}
		samples[polls++] = tx;
		if (tx & F0900_P1_TX_IDLE)
			break;
	}
	pr_notice("AXE SEC trace adapter=%d before=%02x samples=%*ph\n",
		  adapter, before, polls, samples);
	if (tx & F0900_P1_TX_IDLE) {
		if (tx & (F0900_P1_FIFO_FULL | F0900_P1_TXFIFO_BYTES)) {
			step = "tx-not-empty";
			goto failed;
		}
		if (tx & F0900_P1_TX_FAIL) {
			if (!(tx & F0900_P1_GAP_BURST)) {
				step = "tx-fail";
				goto failed;
			}
			/* 0xb0 also occurs on verified transponder changes.
			 * Allow the normal demod search, without assuming lock.
			 */
			b0_completions++;
			pr_notice("AXE SEC B0 adapter=%d epoch=%u count=%u\n",
				  adapter, tune_epoch[adapter], b0_completions);
		}
		return 0;
	}
	step = "tx-timeout";
	ret = -ETIMEDOUT;
failed:
	pr_warn("AXE SEC burst adapter=%d step=%s io_rc=%d cfg=%02x ctl=%02x tx=%02x polls=%d\n",
		adapter, step, ret, cfg, ctl, tx, polls);
	return ret ?: -EIO;
}

static int direct_send(int i, const u8 *bytes, u8 len, u8 mode)
{
	int ret;
	unsigned int step = BIT(i + (len != 4 ? 16 : bytes[2] == 0x38 ? 8 : 12));

	if (!sec_enabled || !sec_direct || (!sec_quattro && !direct_volts[i]))
		return -EACCES;
	if (sec_quattro) {
		/* Fixed wiring supports only the default satellite position. */
		if (len == 4)
			return bytes[3] & (bytes[2] == 0x38 ? 0x0c : 0x0f) ?
			       -EOPNOTSUPP : 0;
		return mode == 3 ? 0 : -EOPNOTSUPP;
	}
	direct_mute(i);
	ret = sec_burst(i, bytes, len, mode);
	/* Only conventional switch commands. Never log SCR/JESS payloads. */
	if (len == 4) {
		bool committed = bytes[2] == 0x38;
		unsigned int port = committed ? (bytes[3] >> 2) & 3 : bytes[3] & 15;

		pr_notice("AXE SEC switch adapter=%d type=%s port=%u data=%02x rc=%d\n",
			  i, committed ? "committed" : "uncommitted", port + 1, bytes[3], ret);
	} else {
		pr_notice("AXE SEC mini adapter=%d burst=%c rc=%d\n",
			  i, mode == 3 ? 'A' : 'B', ret);
	}
	if (ret) {
		direct_failed |= step;
		sec_error = last_send_rc = ret;
		last_send_adapter = i;
		send_errors++;
	} else {
		direct_failed &= ~step;
		sent++;
	}
	return ret;
}

static int sec_mini(struct dvb_frontend *fe, enum fe_sec_mini_cmd burst)
{
	u8 byte = burst == SEC_MINI_A ? 0 : 0xff;
	int ret;

	if (burst != SEC_MINI_A && burst != SEC_MINI_B)
		return -EINVAL;
	mutex_lock(&sec_lock);
	ret = direct_send(sec_index(fe), &byte, 1, burst == SEC_MINI_A ? 3 : 2);
	mutex_unlock(&sec_lock);
	return ret;
}

static int sec_send(struct dvb_frontend *fe, struct dvb_diseqc_master_cmd *cmd)
{
	int i = -1, ret = -EACCES;
	bool jess = (cmd->msg_len == 4 && cmd->msg[0] == 0x70) ||
		    (cmd->msg_len == 5 && cmd->msg[0] == 0x71);
	u8 slot;

	if (cmd->msg_len == 4 && (cmd->msg[0] & 0xfe) == 0xe0 &&
	    (cmd->msg[2] == 0x38 || cmd->msg[2] == 0x39)) {
		mutex_lock(&sec_lock);
		ret = direct_send(sec_index(fe), cmd->msg, 4, STV0900_DISEQC_2_3_PWM);
		goto out;
	}
	if (jess)
		slot = cmd->msg[1] >> 3;
	else if (cmd->msg_len == 5 && cmd->msg[0] == 0xe0 &&
		 cmd->msg[1] == 0x10 && cmd->msg[2] == 0x5a)
		slot = cmd->msg[3] >> 5;
	else {
		mutex_lock(&sec_lock);
		ret = -EOPNOTSUPP;
		goto out;
	}
	mutex_lock(&sec_lock);
	if (!sec_enabled || sec_direct ||
	    sec_index(fe) != (scr_per_fe ? scr_owner : scr_master) || jess != sec_jess ||
	    volts != SEC_VOLTAGE_18)
		goto out;
	for (i = 0; i < 4; i++)
		if (slots[i] == slot)
			break;
	if (i == 4 || (scr_per_fe && i != scr_owner)) {
		i = -1;
		ret = -EINVAL;
		goto out;
	}
	if (current_cmd[i].msg_len != cmd->msg_len ||
	    memcmp(current_cmd[i].msg, cmd->msg, cmd->msg_len))
		searched &= ~BIT(i);
	mutex_lock(&delivery_lock);
	commanded &= ~BIT(i);
	locked &= ~BIT(i);
	WRITE_ONCE(stream_locks, commanded & locked);
	WRITE_ONCE(tune_epoch[i], tune_epoch[i] + 1);
	pr_notice("AXE PAT command adapter=%d epoch=%u dvr_bytes=%zd cmd=%02x%02x\n",
		  i, tune_epoch[i], (ssize_t)dvb_ringbuffer_avail(&streams[i].dev.dvr_buffer),
		  cmd->msg[jess ? 2 : 3], cmd->msg[jess ? 3 : 4]);
	axe_dvr_cut(i, tune_epoch[i]);
	mutex_unlock(&delivery_lock);
	ret = sec_burst(i, cmd->msg, cmd->msg_len, STV0900_DISEQC_2_3_PWM);
	if (!ret) {
		/* A zero tuning word releases this UB, not the shared input. */
		if (jess ? !(cmd->msg[1] & 7) && !cmd->msg[2] :
			   !(cmd->msg[3] & 3) && !cmd->msg[4]) {
			searched &= ~BIT(i);
			memset(&current_cmd[i], 0, sizeof(current_cmd[i]));
		} else {
			current_cmd[i] = *cmd;
			commanded |= BIT(i);
		}
		sent++;
	}
out:
	if (ret && sec_enabled && !sec_direct &&
	    sec_index(fe) == (scr_per_fe ? scr_owner : scr_master)) {
		int power_rc = 0;

		scr_owner = -1;
		sec_error = ret;
		send_errors++;
		last_send_rc = ret;
		last_send_adapter = i;
		/* A failed burst must not power-cycle the other user bands. */
		if (volts == SEC_VOLTAGE_18) {
			power_rc = sec_power(commanded ? SEC_VOLTAGE_13 : SEC_VOLTAGE_OFF);
			if (power_rc)
				sec_power(SEC_VOLTAGE_OFF);
		}
		pr_warn("AXE SEC send failed adapter=%d rc=%d power_rc=%d commanded=%x errors=%u\n",
			i, ret, power_rc, commanded, send_errors);
	}
	mutex_unlock(&sec_lock);
	return ret;
}

static int sec_prepare(int i)
{
	struct i2c_adapter *bus = tuners[0].bus;
	u8 addr = 0x68 + i / 2, iq, clk[2];
	u8 pls[] = { i ? 0 : 4, 0, i ? 1 : 0 };
	const struct dtv_frontend_properties *c = &frontends[i]->dtv_property_cache;
	u16 root = i & 1 ? R0900_P2_PLROOT2 : R0900_P1_PLROOT2;
	int ret;

	if (i & 1) {
		ret = nim_read(bus, addr, R0900_P2_TNRCFG2, &iq);
		if (ret)
			return ret;
		iq &= ~(F0900_P2_TUN_IQSWAP & 255);
		ret = sec_write(addr, R0900_P2_TNRCFG2, &iq, 1);
		if (ret)
			return ret;
		ret = nim_read(bus, addr, R0900_STOPCLK1, clk);
		if (!ret)
			ret = nim_read(bus, addr, R0900_STOPCLK2, clk + 1);
		if (ret)
			return ret;
		clk[0] &= ~((F0900_STOP_CLKPKDT2 | F0900_STOP_CLKADCI2) & 255);
		clk[1] &= ~(F0900_STOP_CLKSAMP2 & 255);
		ret = sec_write(addr, R0900_STOPCLK1, clk, 2);
		if (ret)
			return ret;
	}
	/* Keep the board's default root encoding for Gold 0. */
	if (c->delivery_system == SYS_DVBS2 && c->scrambling_sequence_index) {
		u32 code = c->scrambling_sequence_index;

		pls[0] = 4 | (code >> 16);
		pls[1] = code >> 8;
		pls[2] = code;
	}
	return sec_write(addr, root, pls, sizeof(pls));
}

static enum dvbfe_search sec_search(struct dvb_frontend *fe)
{
	int i = sec_index(fe);
	enum dvbfe_search result = DVBFE_ALGO_SEARCH_FAILED;

	mutex_lock(&sec_lock);
	searched &= ~BIT(i);
	locked &= ~BIT(i);
	WRITE_ONCE(stream_locks, commanded & locked);
	/* With SEC disabled keep the disconnected IF and retune tests usable. */
	if (idle_fault || asleep)
		goto out;
	/* A peer may be between voltage and command ioctls. Let CUSTOM
	 * retry instead of holding sec_lock through a long acquisition.
	 */
	if (sec_enabled && !sec_direct && volts == SEC_VOLTAGE_18)
		goto out;
	if (sec_enabled) {
		/* Same-band retunes need not send any switch command. */
		if (sec_direct) {
			mutex_lock(&delivery_lock);
			direct_mute(i);
			WRITE_ONCE(tune_epoch[i], tune_epoch[i] + 1);
			axe_dvr_cut(i, tune_epoch[i]);
			mutex_unlock(&delivery_lock);
			if (sec_quattro && requested_volts[i]) {
				int input = (requested_high & BIT(i) ? 0 : 2) +
					    (requested_volts[i] == 13);
				int shift = i & 1 ? 0 : 2;

				mutex_lock(&nim_lock);
				rf_pair[i / 2] &= ~(3 << shift);
				rf_pair[i / 2] |= input << shift;
				mutex_unlock(&nim_lock);
				commanded |= BIT(i);
				if (plane_pm) {
					sec_error = quattro_update();
					if (sec_error) {
						direct_mute(i);
						goto out;
					}
				}
				pr_notice("AXE quattro adapter=%d input=%d\n", i, input);
			} else if (!sec_quattro && direct_volts[i] &&
				   !(direct_failed & (0x11111U << i)))
				commanded |= BIT(i);
		}
		if (!(commanded & BIT(i)))
			goto out;
		if (idle_pm && !sec_direct) {
			for (int j = 0; j < 4; j++) {
				if (j != i && (commanded & BIT(j)))
					continue;
				sec_error = rx_power(j, j != i);
				if (sec_error)
					goto out;
			}
		}
		sec_error = sec_prepare(i);
		if (sec_error)
			goto out;
	}
	result = search_orig(fe);
	if (result == DVBFE_ALGO_SEARCH_SUCCESS) {
		if (sec_enabled)
			searched |= BIT(i);
		locked |= BIT(i);
		pr_notice("AXE PAT search adapter=%d epoch=%u success\n", i, tune_epoch[i]);
	}
out:
	WRITE_ONCE(stream_locks, commanded & locked);
	mutex_unlock(&sec_lock);
	return result;
}

static int sec_status(struct dvb_frontend *fe, enum fe_status *status)
{
	int i = sec_index(fe), ret;

	mutex_lock(&sec_lock);
	if (parked & BIT(i)) {
		*status = 0;
		mutex_unlock(&sec_lock);
		return 0;
	}
	ret = status_orig(fe, status);
	/* A late lock after a failed search has no valid result to publish. */
	if (sec_enabled && !(commanded & searched & BIT(i)))
		*status = 0;
	/* A stale carrier after a changed command must not reopen delivery. */
	if (ret || !(*status & FE_HAS_LOCK))
		locked &= ~BIT(i);
	else if ((searched & commanded & BIT(i)) && !(locked & BIT(i))) {
		locked |= BIT(i);
		pr_notice("AXE SEC relock adapter=%d epoch=%u\n", i, tune_epoch[i]);
	}
	WRITE_ONCE(stream_locks, commanded & locked);
	mutex_unlock(&sec_lock);
	return ret;
}

/* STV0900 init resets the tone generator even on a frontend reopen. */
static int sec_init(struct dvb_frontend *fe)
{
	int ret;

	mutex_lock(&sec_lock);
	ret = idle_leave();
	if (!ret && sec_direct && idle_pm) {
		int i = sec_index(fe);

		/* Protect open paths even during SEC setup, before search. */
		ret = rx_power(i, false);
		for (int j = 0; !ret && j < 4; j++)
			if (j != i && !(opened & BIT(j)))
				ret = rx_power(j, true);
		if (!ret && sec_quattro && !opened && !plane_pm)
			ret = quattro_update();
	}
	if (ret) {
		mutex_unlock(&sec_lock);
		return ret;
	}
	if (sec_quattro || (scr_per_fe && scr_owner >= 0 && sec_index(fe) == scr_master)) {
		int i = sec_index(fe);
		u32 field = i & 1 ? F0900_P2_RST_HWARE : F0900_P1_RST_HWARE;
		u8 addr = 0x68 + i / 2, value;

		/* Same TS reset as stv0900_init, without disturbing another
		 * demod using this connector's continuous tone. */
		ret = nim_read(tuners[0].bus, addr, field >> 16, &value);
		if (!ret) {
			value |= field & 255;
			ret = sec_write(addr, field >> 16, &value, 1);
		}
	} else {
		ret = init_orig(fe);
		if (!ret && sec_direct)
			high_band &= ~BIT(sec_index(fe));
	}
	if (!ret)
		opened |= BIT(sec_index(fe));
	else if (sec_direct && idle_pm && !opened) {
		if (!sec_quattro || !direct_off(0xf))
			idle_enter();
	}
	mutex_unlock(&sec_lock);
	return ret;
}

static void sec_install(struct dvb_frontend *fe, int i)
{
	if (!i) {
		search_orig = fe->ops.search;
		status_orig = fe->ops.read_status;
		tone_orig = fe->ops.set_tone;
		init_orig = fe->ops.init;
	}
	fe->ops.init = sec_init;
	fe->ops.search = sec_search;
	fe->ops.read_status = sec_status;
	fe->ops.set_voltage = sec_voltage;
	fe->ops.set_tone = sec_tone;
	fe->ops.diseqc_send_master_cmd = sec_send;
	fe->ops.diseqc_send_burst = sec_mini;
	fe->ops.diseqc_recv_slave_reply = NULL;
}

static int sec_off_locked(void)
{
	int ret = 0;

	if (parked) {
		int rc = idle_leave();

		for (int i = 0; !rc && i < 4; i++)
			rc = rx_power(i, false);
		ret = ret ?: rc;
		if (ret)
			pr_err("AXE idle restore paths failed\n");
	}
	if (sec_enabled) {
		if (sec_direct) {
			int rc = direct_off(0xf);

			ret = ret ?: rc;
			for (int i = 0; i < 4; i++) {
				direct_mute(i);
				supply[i].ops.release_sec(&supply[i]);
			}
			high_band = direct_failed = 0;
			mutex_lock(&nim_lock);
			sec_direct = false;
			sec_quattro = false;
			plane_pm = false;
			mutex_unlock(&nim_lock);
		} else {
			int rc = sec_power(SEC_VOLTAGE_OFF);

			if (!ret)
				ret = rc;
			supply[scr_master].ops.release_sec(&supply[scr_master]);
		}
		sec_enabled = false;
		scr_per_fe = false;
		scr_owner = -1;
		if (ret)
			sec_error = ret;
	}
	return ret;
}

static void sec_shutdown(void)
{
	mutex_lock(&sec_lock);
	sec_off_locked();
	mutex_unlock(&sec_lock);
}

static ssize_t sec_control(struct file *file, const char __user *buf,
			   size_t len, loff_t *pos)
{
	char cmd[32], *cursor;
	bool per_fe;
	u8 master = 0;
	u8 selected[4] = {};
	bool jess, direct, quattro;
	unsigned int seen = 0;
	int ret = 0;

	if (!len || len >= sizeof(cmd))
		return -EINVAL;
	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	cmd[len] = 0;
	if (memchr(cmd, 0, len))
		return -EINVAL;
	if (len == 6 && !memcmp(cmd, "park:", 5) && cmd[5] >= '0' && cmd[5] <= '3') {
		mutex_lock(&sec_lock);
		ret = park_rx(cmd[5] - '0');
		mutex_unlock(&sec_lock);
		return ret ? ret : len;
	}
	if (sysfs_streq(cmd, "off")) {
		mutex_lock(&sec_lock);
		ret = sec_off_locked();
		if (!ret && idle_pm)
			ret = idle_enter();
		mutex_unlock(&sec_lock);
		return ret ? ret : len;
	}
	quattro = sysfs_streq(cmd, "quattro") || sysfs_streq(cmd, "quattro-pm");
	if (!idle_pm && sysfs_streq(cmd, "quattro-pm"))
		return -EINVAL;
	direct = quattro || sysfs_streq(cmd, "direct");
	cursor = cmd;
	per_fe = !strncmp(cursor, "fe:", 3);
	if (per_fe)
		cursor += 3;
	if (!strncmp(cursor, "lnb", 3)) {
		if (cursor[3] < '1' || cursor[3] > '4' || cursor[4] != ':')
			return -EINVAL;
		master = cursor[3] - '1';
		cursor += 5;
	}
	jess = !strncmp(cursor, "jess:", 5);
	if (jess)
		cursor += 5;
	for (int i = 0; !direct && i < 4; i++) {
		char *field = strsep(&cursor, ",");

		if (!field || kstrtou8(field, 10, &selected[i]) ||
		    selected[i] > (jess ? 31 : 7) || (seen & BIT(selected[i])))
			return -EINVAL;
		seen |= BIT(selected[i]);
	}
	if (!direct && cursor)
		return -EINVAL;
	mutex_lock(&sec_lock);
	if (sec_enabled) {
		ret = -EBUSY;
	} else if (direct && !idle_pm && idle_leave()) {
		ret = -EIO;
	} else {
		for (int i = master; i < (direct ? 4 : master + 1); i++) {
			if (lnbh24_attach(&supply[i], tuners[0].bus, 0,
					  LNBH24_TEN | LNBH24_LLC, lnb_addr[i]))
				continue;
			while (i > master) {
				i--;
				supply[i].ops.release_sec(&supply[i]);
			}
			mutex_unlock(&sec_lock);
			return -ENODEV;
		}
		mutex_lock(&nim_lock);
		sec_direct = direct;
		scr_master = master;
		sec_quattro = quattro;
		plane_pm = sysfs_streq(cmd, "quattro-pm");
		rf_pair[0] = 1;
		rf_pair[1] = 11;
		mutex_unlock(&nim_lock);
		memset(direct_volts, 0, sizeof(direct_volts));
		memcpy(slots, selected, sizeof(slots));
		sec_jess = jess;
		scr_per_fe = per_fe;
		scr_owner = -1;
		scr_off_pending = false;
		volts = SEC_VOLTAGE_OFF;
		sent = commanded = locked = searched = sec_error = 0;
		WRITE_ONCE(stream_locks, 0);
		sec_enabled = true;
		if (quattro) {
			memset(requested_volts, 0, sizeof(requested_volts));
			requested_high = 0;
			if (!idle_pm || opened)
				ret = quattro_update();
			if (ret)
				sec_off_locked();
		}
	}
	mutex_unlock(&sec_lock);
	return ret ? ret : len;
}

static int sec_show(struct seq_file *m, void *unused)
{
	mutex_lock(&sec_lock);
	if (sec_direct) {
		seq_printf(m, "enabled=1 mode=%s volts=%u,%u,%u,%u high=%x sent=%u commanded=%x lock=%x rc=%d failed_steps=%05x",
			   sec_quattro ? "quattro" : "direct",
			   direct_volts[0], direct_volts[1], direct_volts[2], direct_volts[3],
			   high_band, sent, commanded, locked, sec_error, direct_failed);
		if (sec_quattro)
			seq_printf(m, " plane_pm=%d HH=%x VH=%x HL=%x VL=%x",
				   plane_pm, plane_users(0), plane_users(1), plane_users(2), plane_users(3));
		seq_putc(m, '\n');
		mutex_unlock(&sec_lock);
		return 0;
	}
	seq_printf(m, "enabled=%d slots=%u,%u,%u,%u volts=%d input=%u sent=%u commanded=%x lock=%x rc=%d\n",
		   sec_enabled, slots[0], slots[1], slots[2], slots[3],
		   volts == SEC_VOLTAGE_OFF ? 0 : volts == SEC_VOLTAGE_13 ? 13 : 18,
		   scr_master + 1, sent, commanded, locked, sec_error);
	mutex_unlock(&sec_lock);
	return 0;
}

static int sec_open(struct inode *inode, struct file *file)
{
	return single_open(file, sec_show, NULL);
}

static const struct proc_ops sec_ops = {
	.proc_open = sec_open, .proc_read = seq_read, .proc_lseek = seq_lseek,
	.proc_release = single_release, .proc_write = sec_control,
};
