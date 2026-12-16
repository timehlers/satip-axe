/* SPDX-License-Identifier: GPL-2.0 */
/* IDL4K: the four logical frontends share the first P1 SEC output. */
#include "lnbh24.h"

static DEFINE_MUTEX(sec_lock);
static struct dvb_frontend supply;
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

static int sec_power(enum fe_sec_voltage v)
{
	int ret = supply.ops.set_voltage(&supply, v);

	if (!ret)
		volts = v;
	if (v == SEC_VOLTAGE_OFF || ret) {
		commanded = locked = searched = 0;
		memset(current_cmd, 0, sizeof(current_cmd));
	}
	WRITE_ONCE(stream_locks, commanded & locked);
	return ret;
}

static int sec_voltage(struct dvb_frontend *fe, enum fe_sec_voltage v)
{
	int ret;

	mutex_lock(&sec_lock);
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

	if (tone != SEC_TONE_OFF)
		return -EOPNOTSUPP;
	mutex_lock(&sec_lock);
	ret = tone_orig(fe, tone);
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

/* Equivalent to the legacy NOREPSTART sequence: STOP between writes,
 * with no other I2C client allowed to observe FIFO addressing mode. */
static int sec_burst(int adapter, const u8 *bytes, u8 len)
{
	struct i2c_adapter *bus = tuners[0].bus;
	u8 select[] = { 0xf1, 0x29, 9 }, restore[] = { 0xf1, 0x29, 8 };
	u8 fifo[7] = { 0xf1, 0xa7 };
	struct i2c_msg msg[] = {
		{ .addr = 0x68, .buf = select, .len = sizeof(select) },
		{ .addr = 0x68, .buf = fifo, .len = 2 + len },
		{ .addr = 0x68, .buf = restore, .len = sizeof(restore) },
	};
	u8 cfg = 0, tx = 0, ctl = 0;
	u8 before, samples[20];
	const char *step = "cfg-before";
	const u8 mask = (F0900_P1_DISTX_MODE | F0900_P1_DISEQC_RESET) & 255;
	int ret, back, select_rc, fifo_rc = 0, polls = 0;

	ret = nim_read(bus, 0x68, R0900_I2CCFG, &cfg);
	if (ret || cfg != 8)
		goto failed;
	step = "ctl-read";
	ret = nim_read(bus, 0x68, R0900_P1_DISTXCTL, &ctl);
	if (ret)
		goto failed;
	if ((ctl & mask) != STV0900_DISEQC_2_3_PWM) {
		ctl = (ctl & ~mask) | STV0900_DISEQC_2_3_PWM;
		step = "ctl-write";
		ret = sec_write(0x68, R0900_P1_DISTXCTL, &ctl, 1);
		if (ret)
			goto failed;
		step = "ctl-verify";
		ret = nim_read(bus, 0x68, R0900_P1_DISTXCTL, &ctl);
		if (ret || (ctl & mask) != STV0900_DISEQC_2_3_PWM)
			goto failed;
	}
	step = "tx-before";
	ret = nim_read(bus, 0x68, R0900_P1_DISTXSTATUS, &before);
	if (ret)
		goto failed;
	memcpy(fifo + 2, bytes, len);
	i2c_lock_bus(bus, I2C_LOCK_SEGMENT);
	select_rc = __i2c_transfer(bus, &msg[0], 1);
	if (select_rc == 1)
		fifo_rc = __i2c_transfer(bus, &msg[1], 1);
	back = __i2c_transfer(bus, &msg[2], 1);
	if (back != 1)
		back = __i2c_transfer(bus, &msg[2], 1);
	i2c_unlock_bus(bus, I2C_LOCK_SEGMENT);
	if (back != 1 || select_rc != 1 || fifo_rc != 1) {
		pr_warn("AXE SEC burst adapter=%d select=%d fifo=%d restore=%d\n",
			adapter, select_rc, fifo_rc, back);
		return -EIO;
	}
	step = "cfg-after";
	ret = nim_read(bus, 0x68, R0900_I2CCFG, &cfg);
	if (ret || cfg != 8)
		goto failed;
	while (polls < ARRAY_SIZE(samples)) {
		msleep(5);
		ret = nim_read(bus, 0x68, R0900_P1_DISTXSTATUS, &tx);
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

static int sec_send(struct dvb_frontend *fe, struct dvb_diseqc_master_cmd *cmd)
{
	int i = -1, ret = -EACCES;
	bool jess = (cmd->msg_len == 4 && cmd->msg[0] == 0x70) ||
		    (cmd->msg_len == 5 && cmd->msg[0] == 0x71);
	u8 slot;

	if (jess)
		slot = cmd->msg[1] >> 3;
	else if (cmd->msg_len == 5 && cmd->msg[0] == 0xe0 &&
		 cmd->msg[1] == 0x10 && cmd->msg[2] == 0x5a)
		slot = cmd->msg[3] >> 5;
	else
		return -EOPNOTSUPP;
	mutex_lock(&sec_lock);
	if (!sec_enabled || jess != sec_jess || volts != SEC_VOLTAGE_18)
		goto out;
	for (i = 0; i < 4; i++)
		if (slots[i] == slot)
			break;
	if (i == 4) {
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
	ret = sec_burst(i, cmd->msg, cmd->msg_len);
	if (!ret) {
		current_cmd[i] = *cmd;
		commanded |= BIT(i);
		sent++;
	}
out:
	if (ret && sec_enabled) {
		int power_rc = 0;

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

static int sec_index(struct dvb_frontend *fe)
{
	struct nim_chip *chip = fe->tuner_priv;
	int i = chip->index * 2;

	return i + (fe != frontends[i]);
}

static int sec_prepare(int i)
{
	struct i2c_adapter *bus = tuners[0].bus;
	u8 addr = 0x68 + i / 2, iq, clk[2];
	u8 pls[] = { i ? 0 : 4, 0, i ? 1 : 0 };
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
	if (sec_enabled) {
		if (!(commanded & BIT(i)))
			goto out;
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
	ret = status_orig(fe, status);
	if (sec_enabled && !(commanded & BIT(i)))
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

static void sec_install(struct dvb_frontend *fe, int i)
{
	if (!i) {
		search_orig = fe->ops.search;
		status_orig = fe->ops.read_status;
		tone_orig = fe->ops.set_tone;
	}
	fe->ops.search = sec_search;
	fe->ops.read_status = sec_status;
	fe->ops.set_voltage = i ? NULL : sec_voltage;
	fe->ops.set_tone = i ? NULL : sec_tone;
	fe->ops.diseqc_send_master_cmd = i ? NULL : sec_send;
	fe->ops.diseqc_send_burst = NULL;
	fe->ops.diseqc_recv_slave_reply = NULL;
}

static int sec_off_locked(void)
{
	int ret = 0;

	if (sec_enabled) {
		ret = sec_power(SEC_VOLTAGE_OFF);
		supply.ops.release_sec(&supply);
		sec_enabled = false;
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
	char cmd[20], *cursor;
	u8 selected[4];
	bool jess;
	unsigned int seen = 0;
	int ret = 0;

	if (!len || len >= sizeof(cmd))
		return -EINVAL;
	if (copy_from_user(cmd, buf, len))
		return -EFAULT;
	cmd[len] = 0;
	if (memchr(cmd, 0, len))
		return -EINVAL;
	if (sysfs_streq(cmd, "off")) {
		mutex_lock(&sec_lock);
		ret = sec_off_locked();
		mutex_unlock(&sec_lock);
		return ret ? ret : len;
	}
	jess = !strncmp(cmd, "jess:", 5);
	cursor = cmd + (jess ? 5 : 0);
	for (int i = 0; i < 4; i++) {
		char *field = strsep(&cursor, ",");

		if (!field || kstrtou8(field, 10, &selected[i]) ||
		    selected[i] > (jess ? 31 : 7) || (seen & BIT(selected[i])))
			return -EINVAL;
		seen |= BIT(selected[i]);
	}
	if (cursor)
		return -EINVAL;
	mutex_lock(&sec_lock);
	if (sec_enabled) {
		ret = -EBUSY;
	} else if (!lnbh24_attach(&supply, tuners[0].bus, 0,
				  LNBH24_TEN | LNBH24_LLC, 0x08)) {
		ret = -ENODEV;
	} else {
		memcpy(slots, selected, sizeof(slots));
		sec_jess = jess;
		volts = SEC_VOLTAGE_OFF;
		sent = commanded = locked = searched = sec_error = 0;
		WRITE_ONCE(stream_locks, 0);
		sec_enabled = true;
	}
	mutex_unlock(&sec_lock);
	return ret ? ret : len;
}

static int sec_show(struct seq_file *m, void *unused)
{
	mutex_lock(&sec_lock);
	seq_printf(m, "enabled=%d slots=%u,%u,%u,%u volts=%d sent=%u commanded=%x lock=%x rc=%d\n",
		   sec_enabled, slots[0], slots[1], slots[2], slots[3],
		   volts == SEC_VOLTAGE_OFF ? 0 : volts == SEC_VOLTAGE_13 ? 13 : 18,
		   sent, commanded, locked, sec_error);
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
