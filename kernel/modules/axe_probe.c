// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/io.h>

static int __init axe_probe_init(void)
{
	void __iomem *bank = ioremap(0xfe700000, 0x12c);

	if (!bank)
		return -ENOMEM;
	/* STx7108 BANK4: PHY tuning, host power requests and acknowledgments. */
	pr_notice("AXE USB BANK4 cfg44=%08x cfg46=%08x sta2=%08x\n",
		  readl(bank + 44 * 4), readl(bank + 46 * 4), readl(bank + 0x124));
	iounmap(bank);
	return 0;
}

static void __exit axe_probe_exit(void)
{
	pr_notice("AXE USB probe unloaded\n");
}

module_init(axe_probe_init);
module_exit(axe_probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("IDL4K read-only USB power snapshot");
