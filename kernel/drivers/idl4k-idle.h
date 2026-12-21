/* SPDX-License-Identifier: GPL-2.0 */
/* Entire board idle only. sec_lock precedes nim_lock, as in sec_search. */
static const struct { u16 reg; u8 clear, set; } idle_steps[] = {
	{ 0xf1e0, 0x02, 0 }, { 0xf1e1, 0x20, 0 },
	{ 0xf1e2, 0x02, 0 }, { 0xf1e3, 0x20, 0 },
	{ 0xf1c2, 0, 0x7a }, { 0xf1c3, 0, 0x1f }, { 0xf1b6, 0, 0x80 },
};
static const u8 idle_regs[] = { 10, 11, 1 };
static struct {
	u8 demod[ARRAY_SIZE(idle_steps)], tuner[ARRAY_SIZE(idle_regs)];
	int steps, regs;
} snapshot[2];
static bool asleep;
module_param_named(standby, asleep, bool, 0444);
module_param_named(standby_fault, idle_fault, bool, 0444);

static int idle_demod(int c, bool wake)
{
	u8 addr = chips[c].demod_address;
	int err = 0;

	while (wake ? snapshot[c].steps : snapshot[c].steps < ARRAY_SIZE(idle_steps)) {
		int i = wake ? --snapshot[c].steps : snapshot[c].steps;
		u16 reg = idle_steps[i].reg;
		u8 val = snapshot[c].demod[i], check;
		int ret;

		if (!wake) {
			ret = nim_read(tuners[c].bus, addr, reg, &val);
			if (ret)
				return ret;
			snapshot[c].demod[i] = val;
			snapshot[c].steps++;
			val = (val & ~idle_steps[i].clear) | idle_steps[i].set;
		}
		ret = sec_write(addr, reg, &val, 1);
		if (reg == R0900_SYNTCTRL)
			msleep(20);
		if (!ret)
			ret = nim_read(tuners[c].bus, addr, reg, &check);
		if (ret || check != val) {
			if (!wake)
				return -EIO;
			err = -EIO;
		}
	}
	return err;
}

static int idle_tuner(int c, bool wake)
{
	struct nim_chip *chip = &tuners[c];
	int err;

	if (wake && !snapshot[c].regs)
		return 0;
	err = nim_gate(chip->bus, c, true);
	if (err)
		goto close;
	while (wake ? snapshot[c].regs : snapshot[c].regs < ARRAY_SIZE(idle_regs)) {
		int i = wake ? --snapshot[c].regs : snapshot[c].regs;
		u8 buf[] = { idle_regs[i], snapshot[c].tuner[i] }, check;
		int ret;

		if (!wake) {
			err = tuner_read(chip->bus, chip->addr, buf[0], &buf[1]);
			if (err)
				break;
			snapshot[c].tuner[i] = buf[1];
			snapshot[c].regs++;
			if (buf[0] == 10)
				buf[1] = (buf[1] & 0xc0) | (c ? 0x30 : 0x0c);
			else
				buf[1] = (buf[1] & ~0x60) | 0x40;
		}
		ret = tuner_write(chip->bus, chip->addr, buf, 2);
		if (!ret)
			ret = tuner_read(chip->bus, chip->addr, buf[0], &check);
		if (ret || check != buf[1]) {
			err = -EIO;
			if (!wake)
				break;
		}
	}
close:
	if (nim_gate(chip->bus, c, false)) {
		gate_fault = true;
		return -EIO;
	}
	return err;
}

static int idle_restore(void)
{
	lockdep_assert_held(&nim_lock);
	for (int c = 1; c >= 0; c--)
		if (idle_demod(c, true))
			idle_fault = true;
	for (int c = 1; c >= 0; c--)
		if (gate_fault || idle_tuner(c, true))
			idle_fault = true;
	/* Restore RF supplies but leave unused PLL banks parked. */
	for (int c = 0; idle_pm && !idle_fault && c < 2; c++) {
		if (nim_gate(tuners[c].bus, c, true) || path_power(&tuners[c]))
			idle_fault = true;
		if (nim_gate(tuners[c].bus, c, false))
			gate_fault = idle_fault = true;
	}
	asleep = false;
	pr_notice("AXE idle wake fault=%d\n", idle_fault);
	return idle_fault ? -EIO : 0;
}

static int idle_leave(void)
{
	int ret;

	lockdep_assert_held(&sec_lock);
	if (!asleep)
		return idle_fault ? -EIO : 0;
	mutex_lock(&nim_lock);
	ret = idle_restore();
	mutex_unlock(&nim_lock);
	return ret;
}

static int idle_enter(void)
{
	int ret = 0;

	lockdep_assert_held(&sec_lock);
	if (opened || asleep || idle_fault || high_band || commanded ||
	    volts != SEC_VOLTAGE_OFF || memchr_inv(direct_volts, 0, 4))
		return 0;
	mutex_lock(&nim_lock);
	if (tuners[0].active || tuners[1].active || gate_fault)
		goto out;
	for (int c = 0; c < 2 && !ret; c++)
		ret = idle_tuner(c, false);
	for (int c = 0; c < 2 && !ret; c++)
		ret = idle_demod(c, false);
	if (ret) {
		pr_err("AXE idle standby rc=%d, rolling back\n", ret);
		idle_restore();
	} else {
		asleep = true;
		pr_notice("AXE idle standby verified\n");
	}
out:
	mutex_unlock(&nim_lock);
	return ret;
}
