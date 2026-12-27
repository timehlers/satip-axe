// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/firmware.h>
#include <linux/dma-direction.h>
#include <crypto/sha2.h>
#include <linux/io.h>
#include <linux/sizes.h>
#include <linux/seq_file.h>
#ifdef AXE_BATCH
#include "../rt-batch.h"
#ifdef AXE_FEED
#include "feed-expected.h"
#elif defined(AXE_RING)
#include "ring-expected.h"
#elif defined(AXE_TICKS)
#include "ticks-expected.h"
#else
#include "batch-expected.h"
#endif
#define USER_NODE AXE_BATCH_NODE
#define RT_FILE "axe-rt-batch.bin"
#else
#define USER_NODE "axe_rt_user"
#define RT_FILE "axe-rt.bin"
#ifdef AXE_QUICK_TEST
#include "quick-expected.h"
#else
#include "expected.h"
#endif
#endif

#define RT_BASE 0x78000000UL
extern int axe_rt_sync_v1(unsigned long, size_t, enum dma_data_direction);
static u8 rt_blob[RT_BYTES];
static bool rt_reserved;
static DEFINE_MUTEX(rt_lock);
static const char *rt_result = "untested";

static int rt_ready(void)
{
	unsigned long addr;

	if (!rt_reserved || __raw_readl(0xfde20000) != 0x1d443041 ||
	    __raw_readl(0xfde20034) != 0x10138 ||
	    __raw_readl(0xfde2003c) != 0x10138 ||
	    (__raw_readl(0xfde2000c) & 3) ||
	    __raw_readl(0xfde30004) != 0xd ||
	    __raw_readl(0xfde30008) != 2 ||
	    __raw_readl(0xfde3000c) != 0xf ||
	    __raw_readl(0xff000044) != 0xa320 ||
	    __raw_readl(0xfde30018))
		return false;
	for (addr = RT_BASE; addr < RT_BASE + SZ_4M; addr += PAGE_SIZE)
		if (!pfn_valid(PHYS_PFN(addr)) || !PageReserved(pfn_to_page(PHYS_PFN(addr))))
			return false;
	return true;
}

#include "../rt-backend.h"
static int rt_show(struct seq_file *m, void *unused)
{
	mutex_lock(&rt_lock);
	seq_printf(m, "AXE RT bench reserved=%d ready=%d base=78000000 blob=%zu result=%s used=%u prr=%08x count=%u jobs=%u/%u safe=%u\n",
		   rt_reserved, rt_ready(), sizeof(rt_blob), rt_result, guard_rt.used,
		   last_rt.prr, last_rt.count, completed, JOBS, safe_stop);
	mutex_unlock(&rt_lock);
	return 0;
}

static int rt_open(struct inode *inode, struct file *file)
{
	return single_open(file, rt_show, NULL);
}

static ssize_t rt_write(struct file *file, const char __user *buf, size_t n, loff_t *pos)
{
	char cmd[sizeof("start-rt-once\n")-1];
	void *ram = __va(RT_BASE);
	int err = -EBUSY;

	BUILD_BUG_ON(sizeof(rt_blob) != SZ_128K);
	if (!capable(CAP_SYS_RAWIO))
		return -EPERM;
	if ((n != 6 && n != sizeof(cmd)) || copy_from_user(cmd, buf, n))
		return -EINVAL;
	mutex_lock(&rt_lock);
#ifdef AXE_RESTART_TEST
	if (n == 6 && !memcmp(cmd, "again\n", 6)) {
		if (!can_restart())
			goto out;
		goto ram_check;
	}
#endif
	if (guard_rt.used)
		goto out;
	if (n == sizeof(cmd)) {
		err = rt_attempt(cmd, n);
		goto out;
	}
	if (memcmp(cmd, "check\n", n))
		goto out;
	if (!rt_ready()) {
		rt_result = "blocked";
		goto out;
	}
#ifdef AXE_RESTART_TEST
ram_check:
#endif
	/* Purge both cache levels before comparing from the HOST. */
	memcpy(ram, rt_blob, sizeof(rt_blob));
	axe_rt_sync_v1(RT_BASE, sizeof(rt_blob), DMA_BIDIRECTIONAL);
	err = memcmp(ram, rt_blob, sizeof(rt_blob)) ? -EIO : 0;
	memset(ram, 0, sizeof(rt_blob));
	axe_rt_sync_v1(RT_BASE, sizeof(rt_blob), DMA_BIDIRECTIONAL);
	if (memchr_inv(ram, 0, sizeof(rt_blob)))
		err = -EIO;
	rt_result = err ? "FAIL" : "PASS";
#ifdef AXE_RESTART_TEST
	if (!err && guard_rt.used)
		restart_session();
#endif
out:
	mutex_unlock(&rt_lock);
	return err ? err : (ssize_t)n;
}

static const struct proc_ops rt_ops = {
	.proc_open = rt_open, .proc_read = seq_read, .proc_write = rt_write,
	.proc_lseek = seq_lseek, .proc_release = single_release,
};

static int __init rt_register(void)
{
	const struct firmware *fw;
	u8 digest[SHA256_DIGEST_SIZE], expected[SHA256_DIGEST_SIZE];
	int err;

	if (axe_rt_sync_v1(RT_BASE, sizeof(rt_blob), DMA_BIDIRECTIONAL))
		return -ENODEV;
	rt_reserved = true;
	if (!rt_ready())
		return -EBUSY;
	err = request_firmware_direct(&fw, RT_FILE, NULL);
	if (err)
		return err;
	err = -EBADMSG;
	if (fw->size == sizeof(rt_blob) && !hex2bin(expected, RT_SHA256, sizeof(expected))) {
		sha256(fw->data, fw->size, digest);
		if (!memcmp(expected, digest, sizeof(expected))) {
			memcpy(rt_blob, fw->data, sizeof(rt_blob));
			err = 0;
		}
	}
	release_firmware(fw);
	if (err)
		return err;
	if (!proc_create(USER_NODE, 0600, NULL, &user_ops))
		return -ENOMEM;
	if (!proc_create("axe_rt_check", 0600, NULL, &rt_ops)) {
		remove_proc_entry(USER_NODE, NULL);
		return -ENOMEM;
	}
	return 0;
}
static void __exit rt_unregister(void)
{
	remove_proc_entry("axe_rt_check", NULL);
	remove_proc_entry(USER_NODE, NULL);
}
module_init(rt_register);
module_exit(rt_unregister);
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(RT_FILE);
