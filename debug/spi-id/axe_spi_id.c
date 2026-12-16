// SPDX-License-Identifier: GPL-2.0-only
/* IDL4K STx7108 cut 2: use only an already configured ST SPI FSM.
 * Register layout and RDID sequence from ST's stm_spi_fsm.{c,h}.
 */
#include <linux/module.h>
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/iopoll.h>

#if !defined(CONFIG_CPU_SUBTYPE_STX7108) || !defined(CONFIG_CPU_LITTLE_ENDIAN)
#error Only for the little-endian AXE STx7108 kernel
#endif

#define BASE 0xfe902000
#define SIZE 0x500
#define DIVIDER 0x10
#define MODE 0x18
#define SEQ 0x100
#define START 0x140
#define STATUS 0x144
#define FIFO 0x300
#define IDLE BIT(4)
#define WORDS(s) (((s) >> 5) & 0x7f)

static char result[224];

static int show_result(char *buf, const struct kernel_param *kp)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", result);
}
static const struct kernel_param_ops ops = { .get = show_result };
module_param_cb(result, &ops, NULL, 0400);

struct sample {
	u32 data[2];
	unsigned int count;
};

static int read_id(void __iomem *base, struct sample *id)
{
	static const u32 seq[16] = {
		[0] = 8 * 8,
		[4] = (8 << 8) | 0x9f,    /* RDID, one pad */
		[12] = 0x000f2611,        /* CMD1, DATA_READ, STOP */
	};
	u32 s = readl(base + STATUS);
	int i;

	if (!(s & IDLE) || WORDS(s))
		return -EBUSY;
	for (i = 0; i < ARRAY_SIZE(seq); i++)
		writel(seq[i], base + SEQ + 4 * i);
	writel(BIT(7) | BIT(6) | BIT(0), base + START);

	/* Drain as words arrive. A single word contains the 3-byte ID,
	 * but does not prove that an 8-byte data read would be complete.
	 */
	while (id->count < ARRAY_SIZE(id->data)) {
		if (readl_poll_timeout(base + STATUS, s, WORDS(s), 5, 20000))
			break;
		if (WORDS(s) > ARRAY_SIZE(id->data) - id->count)
			return -EIO;
		id->data[id->count++] = readl(base + FIFO);
	}
	if (readl_poll_timeout(base + STATUS, s, s & IDLE, 10, 20000))
		return -ETIMEDOUT;
	if (WORDS(s))
		return -EIO;
	return id->count ? 0 : -ETIMEDOUT;
}

static int __init probe_id(void)
{
	void __iomem *base;
	struct sample a = {}, b = {};
	u32 mode, div, probe_div, final_div, s;
	int rc = -EOPNOTSUPP;

	/* ST's stx7108_early_device_init: SYS_STA_BANK1[0], not CPU PVR. */
	base = ioremap(0xfde20000, 4);
	if (!base)
		return -ENOMEM;
	s = readl(base);
	iounmap(base);
	if ((s >> 28) != 1) {
		scnprintf(result, sizeof(result), "devid=%08x not cut 2; skipped", s);
		return 0;
	}
	if (!request_mem_region(BASE, SIZE, "axe-spi-id"))
		return -EBUSY;
	base = ioremap(BASE, SIZE);
	if (!base) {
		release_mem_region(BASE, SIZE);
		return -ENOMEM;
	}
	mode = readl(base + MODE);
	probe_div = div = readl(base + DIVIDER);
	s = readl(base + STATUS);
	if (mode == 8 && div >= 2 && div <= 128 && !(div & 1)) {
		if (!(s & IDLE) || WORDS(s)) {
			rc = -EBUSY;
			goto report;
		}
		/* ST RnDHV00020914: use 6 instead of 4 for transfers. */
		if (div == 4) {
			writel(6, base + DIVIDER);
			probe_div = readl(base + DIVIDER);
		}
		rc = div == 4 && probe_div != 6 ? -EIO : read_id(base, &a);
		if (!rc)
			rc = read_id(base, &b);
		/* Confirm the candidate seen on .3, not just two equal replies. */
		if (!rc && ((a.data[0] & 0xffffff) != 0x1526c2 ||
			    memcmp(a.data, b.data, 3) || a.count != b.count))
			rc = -EIO;
		if (div == 4) {
			u32 status;

			/* Never switch clocks mid-transfer, even after timeout. */
			if (!readl_poll_timeout(base + STATUS, status,
						status & IDLE, 10, 20000))
				writel(div, base + DIVIDER);
			else
				rc = -ETIMEDOUT;
		}
	}
report:
	final_div = readl(base + DIVIDER);
	if (!rc && final_div != div)
		rc = -EIO;
	scnprintf(result, sizeof(result),
		  "mode=%08x div=%u probe_div=%u final_div=%u status=%08x final=%08x rc=%d words=%u/%u id=%*phN repeat=%*phN",
		  mode, div, probe_div, final_div, s, readl(base + STATUS),
		  rc, a.count, b.count, (int)a.count * 4, a.data,
		  (int)b.count * 4, b.data);
	iounmap(base);
	release_mem_region(BASE, SIZE);
	return 0;
}
static void __exit remove_id(void) {}
module_init(probe_id);
module_exit(remove_id);
MODULE_LICENSE("GPL");
