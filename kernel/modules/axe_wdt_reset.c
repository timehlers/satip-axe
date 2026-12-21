// SPDX-License-Identifier: GPL-2.0
/* IDL4K boot/runtime watchdog. Never run alongside other WDT users. */
#include <linux/reboot.h>
#include <linux/limits.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <asm/processor.h>
#include <asm/watchdog.h>

#define INTC_IPRB 0xffd00008
#define ST40_WTCSR2 0xffc0001c
/* With CKS3 set, selectors 6 and 7 divide Pclk by 2^23 and 2^25. */
static u8 reset_mode;
static bool runtime;
static unsigned int pings;
module_param(runtime, bool, 0400);
module_param(pings, uint, 0400);
MODULE_PARM_DESC(pings, "Refreshes since arming, saturates at UINT_MAX");
MODULE_PARM_DESC(runtime, "Select ~86 s instead of ~21.5 s; does not arm");

static DEFINE_MUTEX(test_lock);
static bool ready, armed, owned;
static bool paused;
module_param(paused, bool, 0400);
static u8 saved;
static bool boot_check;
static int marker = -1;
module_param(boot_check, bool, 0);
module_param(marker, int, 0400);
MODULE_PARM_DESC(boot_check, "Consume idle CKS3 marker during boot only");
MODULE_PARM_DESC(marker, "0 clean, 1 consumed, -1 unchecked or unsafe");

static int disarm(void)
{
	if (!owned)
		return 0;
	sh_wdt_write_csr(reset_mode);
	if (sh_wdt_read_csr() & WTCSR_TME)
		goto failed;
	sh_wdt_write_csr(0);
	__raw_writew(0xaa00, ST40_WTCSR2);
	sh_wdt_write_cnt(saved);
	if (sh_wdt_read_csr() || __raw_readb(ST40_WTCSR2) ||
	    sh_wdt_read_cnt() != saved)
		goto failed;
	armed = false;
	owned = false;
	pr_notice("AXE WDT reset cancelled, registers restored\n");
	return 0;
failed:
	pr_emerg("AXE WDT restore failed, reset possible\n");
	return -EIO;
}

static int arm(void)
{
	if (owned || sh_wdt_read_csr() || __raw_readb(ST40_WTCSR2) ||
	    (__raw_readw(INTC_IPRB) & 0xf000))
		return -EBUSY;
	saved = sh_wdt_read_cnt();
	owned = true;
	__raw_writew(0xaa01, ST40_WTCSR2);
	if (__raw_readb(ST40_WTCSR2) != 1)
		goto failed;
	sh_wdt_write_csr(reset_mode);
	sh_wdt_write_cnt(0);
	if (sh_wdt_read_csr() != reset_mode || sh_wdt_read_cnt() ||
	    __raw_readb(ST40_WTCSR2) != 1)
		goto failed;
	sh_wdt_write_csr(reset_mode | WTCSR_TME);
	if (sh_wdt_read_csr() != (reset_mode | WTCSR_TME))
		goto failed;
	armed = true;
	pings = 0;
	pr_notice("AXE WDT hardware reset armed (~%s s), write 0 to cancel\n",
		  runtime ? "86" : "21.5");
	return 0;
failed:
	disarm();
	return -EIO;
}

static int set_armed(const char *val, const struct kernel_param *kp)
{
	int ret;

	mutex_lock(&test_lock);
	if (!ready)
		ret = -EPERM; /* Reject insmod parameters, including armed=1. */
	else if (paused)
		ret = sysfs_streq(val, "ping") ? 0 : -EBUSY;
	else if (sysfs_streq(val, "1"))
		ret = arm();
	else if (sysfs_streq(val, "0"))
		ret = disarm();
	else if (sysfs_streq(val, "ping") && armed) {
		if (sh_wdt_read_csr() != (reset_mode | WTCSR_TME) ||
		    __raw_readb(ST40_WTCSR2) != 1)
			ret = -EIO;
		else {
			sh_wdt_write_cnt(0);
			if (pings < UINT_MAX)
				pings++;
			ret = 0;
		}
	} else
		ret = -EINVAL;
	mutex_unlock(&test_lock);
	return ret;
}

static const struct kernel_param_ops armed_ops = {
	.set = set_armed,
	.get = param_get_bool,
};
module_param_cb(armed, &armed_ops, &armed, 0600);
MODULE_PARM_DESC(armed, "After load only: 1 starts hardware reset, ping refreshes, 0 cancels");

/* Opening the device is inert. Only the requesting file may resume it.
 * Last close also resumes after process death. Never reset during erase. */
static int resume_wdt(struct file *file)
{
	int ret = 0;

	mutex_lock(&test_lock);
	if (file->private_data == &paused) {
		file->private_data = NULL;
		paused = false;
		if (ready && (ret = arm()))
			pr_emerg("AXE WDT rearm failed after NAND repair: %d\n", ret);
	}
	mutex_unlock(&test_lock);
	return ret;
}

static ssize_t maintenance_write(struct file *file, const char __user *buf,
				 size_t len, loff_t *pos)
{
	char cmd[6];
	int ret;

	if (len != sizeof(cmd) || copy_from_user(cmd, buf, len))
		return -EINVAL;
	if (!memcmp(cmd, "RESUME", len)) {
		ret = resume_wdt(file);
		return ret ? ret : (ssize_t)len;
	}
	if (memcmp(cmd, "PAUSE\n", len))
		return -EINVAL;
	mutex_lock(&test_lock);
	if (!ready || !runtime || !armed || !owned || paused)
		ret = -EBUSY;
	else {
		ret = disarm();
		if (!ret) {
			paused = true;
			file->private_data = &paused;
		}
	}
	mutex_unlock(&test_lock);
	return ret ? ret : (ssize_t)len;
}

static int maintenance_close(struct inode *inode, struct file *file)
{
	return resume_wdt(file);
}

static const struct file_operations maintenance_ops = {
	.owner = THIS_MODULE,
	.write = maintenance_write,
	.release = maintenance_close,
};

static struct miscdevice maintenance_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "axe-wdt-maintenance",
	.fops = &maintenance_ops,
	.mode = 0600,
};
static bool registered;

static int wdt_shutdown(struct notifier_block *nb, unsigned long event, void *data)
{
	mutex_lock(&test_lock);
	ready = false;
	disarm();
	mutex_unlock(&test_lock);
	return NOTIFY_DONE;
}

static struct notifier_block shutdown_nb = { .notifier_call = wdt_shutdown };

static int __init test_init(void)
{
	int ret;

	if (__raw_readl(CCN_PVR) != 0x04909300 ||
	    __raw_readl(CCN_PRR) != 0x0000a320)
		return -ENODEV;
	if (runtime && boot_check)
		return -EINVAL;
	reset_mode = WTCSR_WT | (runtime ? WTCSR_CKS_4096 : WTCSR_CKS_2048);
	ret = register_reboot_notifier(&shutdown_nb);
	if (ret)
		return ret;
	pr_notice("AXE WDT idle WTCSR=%02x WTCSR2=%02x WTCNT=%02x IPRB=%04x\n",
		  sh_wdt_read_csr(), __raw_readb(ST40_WTCSR2),
		  sh_wdt_read_cnt(), __raw_readw(INTC_IPRB));
	/* CKS3 survives even a subsequent warm restart. It is not a reset cause. */
	if (boot_check && !sh_wdt_read_csr() &&
	    !(__raw_readw(INTC_IPRB) & 0xf000)) {
		u8 csr2 = __raw_readb(ST40_WTCSR2);

		if (!csr2) {
			marker = 0;
		} else if (csr2 == 1) {
			__raw_writew(0xaa00, ST40_WTCSR2);
			if (!__raw_readb(ST40_WTCSR2) && !sh_wdt_read_csr()) {
				marker = 1;
				pr_notice("AXE WDT CKS3 marker cleared, WTCSR2=00\n");
			}
		}
	}
	if (boot_check && marker < 0)
		pr_warn("AXE WDT marker check failed, refusing boot watchdog\n");
	mutex_lock(&test_lock);
	ready = true;
	mutex_unlock(&test_lock);
	if (runtime) {
		registered = !misc_register(&maintenance_dev);
		if (!registered)
			pr_warn("AXE WDT live maintenance unavailable\n");
	}
	return 0;
}

static void __exit test_exit(void)
{
	if (registered)
		misc_deregister(&maintenance_dev);
	unregister_reboot_notifier(&shutdown_nb);
	mutex_lock(&test_lock);
	ready = false;
	disarm();
	mutex_unlock(&test_lock);
}
module_init(test_init);
module_exit(test_exit);
MODULE_LICENSE("GPL");
