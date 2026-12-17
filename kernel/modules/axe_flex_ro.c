// SPDX-License-Identifier: GPL-2.0-only
/* IDL4K CS0, based on ST's stm_nand_flex.c and mach-idl4k/setup.c. */
#include <linux/module.h>
#include <linux/crc32.h>
#include <linux/namei.h>
#include <linux/mount.h>
#include <linux/major.h>
#include <linux/vmalloc.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/mtd/rawnand.h>
#include <linux/mtd/partitions.h>
#include <linux/unaligned.h>

#define FLEX_BASE 0xfe901000
#define RBN 0x004
#define MODE 0x100
#define WRITE_CFG 0x10c
#define READ_CFG 0x110
#define COMMAND 0x114
#define ADDRESS 0x118
#define DATA 0x120
#define CS BIT(31)
#define ONE BIT(28)

static void __iomem *regs;
static struct nand_controller ctrl;
static struct nand_chip flash;
static bool data_rw;
static bool all_rw;
module_param(all_rw, bool, 0400);
MODULE_PARM_DESC(all_rw, "Enable the five IDL4K partitions, excluding reserved BBT blocks");
static bool enabled;
module_param(data_rw, bool, 0400);
MODULE_PARM_DESC(data_rw, "Allow data partition writes after scan and BBT checks");
#define DATA_START 0x04420000
#define DATA_END   0x07f80000

/* Count completed MTD operations, not just commands sent to FLEX.
 * JFFS2 verifies each erased block before writing its OOB cleanmarker. */
static DECLARE_BITMAP(pending, (DATA_END - DATA_START) / SZ_128K);
static atomic_t erases = ATOMIC_INIT(0);
static atomic_t markers = ATOMIC_INIT(0);
static atomic_t errors = ATOMIC_INIT(0);
static DEFINE_MUTEX(change_lock);

static void lock_writes(loff_t addr, int ret)
{
	atomic_inc(&errors);
	pr_err("AXE FLEX failure at %llx rc=%d; writes blocked until reboot\n",
	       (unsigned long long)addr, ret);
}
static typeof(((struct mtd_info *)0)->_erase) original_erase;
static typeof(((struct mtd_info *)0)->_write_oob) original_write;
static typeof(((struct mtd_info *)0)->_read_oob) original_read;

static int get_stats(char *buf, const struct kernel_param *kp)
{
	return scnprintf(buf, PAGE_SIZE, "erases=%d markers=%d errors=%d\n",
			 atomic_read(&erases), atomic_read(&markers), atomic_read(&errors));
}
static const struct kernel_param_ops stats_ops = { .get = get_stats };
module_param_cb(data_stats, &stats_ops, NULL, 0400);

/* Snapshot only the scan result. Reporting must not issue NAND commands. */
static char nand_info[160];

static int get_nand_info(char *buf, const struct kernel_param *kp)
{
	return scnprintf(buf, PAGE_SIZE, "%s\n", nand_info);
}
static const struct kernel_param_ops info_ops = { .get = get_nand_info };
module_param_cb(nand_info, &info_ops, NULL, 0400);

/* Master callbacks receive absolute offsets. Never span partition boundaries. */
static bool allowed_range(u64 start, u64 len)
{
	static const u32 ends[] = { 0x20000, 0x420000, 0x2420000, DATA_START, DATA_END };
	unsigned int i;

	if (!len || (!all_rw && start < DATA_START))
		return false;
	for (i = 0; i < ARRAY_SIZE(ends); i++)
		if (start < ends[i])
			return len <= ends[i] - start;
	return false;
}

static int count_erase(struct mtd_info *mtd, struct erase_info *req)
{
	int ret;

	if (!allowed_range(req->addr, req->len) ||
	    !IS_ALIGNED(req->addr | req->len, SZ_128K))
		return -EINVAL;
	mutex_lock(&change_lock);
	if (atomic_read(&errors)) {
		mutex_unlock(&change_lock);
		return -EROFS;
	}
	ret = original_erase(mtd, req);
	if (ret) {
		lock_writes(req->addr, ret);
	} else {
		if (req->addr >= DATA_START)
			bitmap_set(pending, (req->addr - DATA_START) / SZ_128K,
				   req->len / SZ_128K);
		atomic_add(req->len / SZ_128K, &erases);
	}
	mutex_unlock(&change_lock);
	return ret;
}

static int count_write(struct mtd_info *mtd, loff_t to, struct mtd_oob_ops *ops)
{
	loff_t block;
	int ret;

	if (ops->mode == MTD_OPS_RAW || !IS_ALIGNED(to | ops->len, 2048) ||
	    !allowed_range(to, ops->len ?: 2048))
		return -EINVAL;
	if (ops->ooblen && (to < DATA_START || ops->len ||
	    !IS_ALIGNED(to, SZ_128K) || ops->mode != MTD_OPS_AUTO_OOB ||
	    ops->ooboffs || ops->ooblen != 8 || !ops->oobbuf ||
	    memcmp(ops->oobbuf, "\x85\x19\x03\x20\x08\x00\x00\x00", 8)))
		return -EINVAL;
	mutex_lock(&change_lock);
	if (atomic_read(&errors)) {
		mutex_unlock(&change_lock);
		return -EROFS;
	}
	for (block = round_down(to, SZ_128K); block < to + (ops->len ?: 2048);
	     block += SZ_128K) {
		ret = mtd->_block_isbad(mtd, block);
		if (ret) {
			mutex_unlock(&change_lock);
			return ret < 0 ? ret : -EIO;
		}
	}
	ret = original_write(mtd, to, ops);
	if (ret || ops->retlen != ops->len || ops->oobretlen != ops->ooblen) {
		ret = ret ?: -EIO;
		lock_writes(to, ret);
	} else if (to >= DATA_START && to < DATA_END && IS_ALIGNED(to, SZ_128K) &&
		   !ops->len && ops->mode == MTD_OPS_AUTO_OOB && !ops->ooboffs &&
		   ops->ooblen == 8 && ops->oobbuf &&
		   !memcmp(ops->oobbuf, "\x85\x19\x03\x20\x08\x00\x00\x00", 8) &&
		   test_and_clear_bit((to - DATA_START) / SZ_128K, pending)) {
		atomic_inc(&markers);
	}
	mutex_unlock(&change_lock);
	return ret;
}

/* Serialize reads with the entire refresh, not just individual NAND ops.
 * The maintenance path below calls the saved callbacks under this lock. */
static int guarded_read(struct mtd_info *mtd, loff_t from, struct mtd_oob_ops *ops)
{
	int ret;

	mutex_lock(&change_lock);
	ret = original_read(mtd, from, ops);
	mutex_unlock(&change_lock);
	return ret;
}

static const u8 cleanmarker[] = { 0x85, 0x19, 3, 0x20, 8, 0, 0, 0 };

static int check_pages(struct mtd_info *mtd, u32 start, u8 *buf,
		       u64 corrected, bool marker)
{
	unsigned int i;

	for (i = 0; i < 64; i++) {
		u8 spare[64];
		struct mtd_oob_ops ops = {
			.mode = MTD_OPS_PLACE_OOB, .len = 2048,
			.datbuf = buf + i * 2048, .oobbuf = spare, .ooblen = 64,
		};
		int ret = original_read(mtd, start + i * 2048, &ops);

		if (ret < 0 || !!ret != !!(corrected & BIT_ULL(i)) ||
		    ops.retlen != 2048 || ops.oobretlen != 64)
			return -EIO;
		if (!i && marker) {
			if (memcmp(spare + 2, cleanmarker, 8))
				return -EINVAL;
			memset(spare + 2, 0xff, 8);
		}
		if (memchr_inv(spare, 0xff, 40))
			return -EINVAL;
	}
	return 0;
}

/* No arbitrary input data: rewrite only a freshly corrected block matching
 * the userspace preflight. Preallocate everything before blocking readers. */
static int refresh_data(const char *val, const struct kernel_param *kp)
{
	struct mtd_info *mtd = nand_to_mtd(&flash);
	struct erase_info req = { .len = SZ_128K };
	struct path path;
	struct super_block *sb;
	unsigned int block, crc, marker, i;
	unsigned long long mask;
	char extra;
	u8 *buf;
	int ret = -EIO;

	if (!enabled || !capable(CAP_SYS_RAWIO) ||
	    sscanf(val, "%u %llx %x %u %c", &block, &mask, &crc, &marker, &extra) != 4 ||
	    !mask || marker > 1 || block >= (DATA_END - DATA_START) / SZ_128K)
		return -EINVAL;
	req.addr = DATA_START + block * SZ_128K;
	buf = vmalloc(2 * SZ_128K);
	if (!buf)
		return -ENOMEM;
	if (kern_path("/mnt/data", LOOKUP_DIRECTORY, &path))
		goto free_buf;
	sb = path.dentry->d_sb;
	if (!down_read_trylock(&sb->s_umount))
		goto put_path;
	if (sb->s_dev != MKDEV(MTD_BLOCK_MAJOR, 4) || !sb_rdonly(sb) ||
	    strcmp(sb->s_type->name, "jffs2"))
		goto unlock_sb;
	mutex_lock(&change_lock);
	if (atomic_read(&errors) || mtd->_block_isbad(mtd, req.addr) ||
	    check_pages(mtd, req.addr, buf, mask, marker) ||
	    ~crc32_le(~0U, buf, SZ_128K) != crc)
		goto out;
	if (original_erase(mtd, &req))
		goto failed;
	atomic_inc(&erases);
	if (marker) {
		struct mtd_oob_ops ops = {
			.mode = MTD_OPS_AUTO_OOB, .oobbuf = (u8 *)cleanmarker, .ooblen = 8,
		};

		if (original_write(mtd, req.addr, &ops) || ops.oobretlen != 8)
			goto failed;
		atomic_inc(&markers);
	}
	for (i = 0; i < SZ_128K; i += 2048) {
		struct mtd_oob_ops ops = {
			.mode = MTD_OPS_PLACE_OOB, .datbuf = buf + i, .len = 2048,
		};

		if (!memchr_inv(buf + i, 0xff, 2048))
			continue;
		if (original_write(mtd, req.addr + i, &ops) || ops.retlen != 2048)
			goto failed;
	}
	if (check_pages(mtd, req.addr, buf + SZ_128K, 0, marker) ||
	    memcmp(buf, buf + SZ_128K, SZ_128K))
		goto failed;
	ret = 0;
	goto out;
failed:
	lock_writes(req.addr, ret);
out:
	mutex_unlock(&change_lock);
unlock_sb:
	up_read(&sb->s_umount);
put_path:
	path_put(&path);
free_buf:
	vfree(buf);
	return ret;
}
static const struct kernel_param_ops refresh_ops = { .set = refresh_data };
module_param_cb(refresh_data, &refresh_ops, NULL, 0200);

/* ST's primary and mirror signatures, never create, scrub or update. */
#define TABLE(sig) { .options = NAND_BBT_LASTBLOCK | NAND_BBT_2BIT | \
	NAND_BBT_VERSION | NAND_BBT_PERCHIP, .offs = 8, .len = 4, \
	.veroffs = 12, .maxblocks = 4, .pattern = (u8 *)(sig) }
static struct nand_bbt_descr primary = TABLE("Bbt0");
static struct nand_bbt_descr mirror = TABLE("1tbB");

#define PART(label, start, bytes) { .name = "nand-" label, .offset = start, \
	.size = bytes, .mask_flags = MTD_WRITEABLE }
static struct mtd_partition parts[] = {
	PART("env",    0x0000000, 0x0020000),
	PART("system", 0x0020000, 0x0400000),
	PART("fw1",    0x0420000, 0x2000000),
	PART("fw2",    0x2420000, 0x2000000),
	PART("data",   DATA_START, 0x3be0000),
};

/* Reject split operations: every destructive command must carry its own
 * absolute row, confirmation and wait. Never expose the four BBT blocks. */
static int validate_change(const struct nand_operation *op)
{
	const struct nand_op_instr *in = op->instrs;
	bool erase = in[0].ctx.cmd.opcode == NAND_CMD_ERASE1;
	unsigned int n = erase ? 4 : 5;
	const u8 *a;
	u32 row, col;

	if (op->ninstrs != n || in[1].type != NAND_OP_ADDR_INSTR ||
	    in[1].ctx.addr.naddrs != (erase ? 2 : 4) ||
	    in[n-2].type != NAND_OP_CMD_INSTR ||
	    in[n-2].ctx.cmd.opcode != (erase ? NAND_CMD_ERASE2 : NAND_CMD_PAGEPROG) ||
	    in[n-1].type != NAND_OP_WAITRDY_INSTR)
		return -EOPNOTSUPP;
	a = in[1].ctx.addr.addrs;
	row = get_unaligned_le16(a + (erase ? 0 : 2));
	if (!allowed_range(row * 2048, erase ? SZ_128K : 2048))
		return -EROFS;
	if (erase)
		return row % 64 ? -EINVAL : 0;
	if (in[2].type != NAND_OP_DATA_OUT_INSTR)
		return -EINVAL;
	col = get_unaligned_le16(a);
	if (!col && in[2].ctx.data.len == 2112)
		return 0;
	/* JFFS2 cleanmarker: only the free OOB bytes in the first page. */
	return row >= DATA_START / 2048 && col == 2048 && !(row % 64) && in[2].ctx.data.len == 64 ?
		0 : -EINVAL;
}

static void write_data(const u8 *buf, unsigned int len)
{
	writel(CS, regs + WRITE_CFG);
	for (; len; len -= 4, buf += 4)
		writel(get_unaligned_le32(buf), regs + DATA);
	writel(CS | ONE, regs + WRITE_CFG);
}

static void read_data(u8 *buf, unsigned int len)
{
	if (len >= 4) {
		writel(CS, regs + READ_CFG);
		while (len >= 4) {
			put_unaligned_le32(readl(regs + DATA), buf);
			buf += 4;
			len -= 4;
		}
		writel(CS | ONE, regs + READ_CFG);
	}
	while (len--)
		*buf++ = readl(regs + DATA);
}

static int execute(struct nand_chip *chip, const struct nand_operation *op,
		   bool check_only)
{
	unsigned int i, j;
	u32 status;

	if (op->cs || !op->ninstrs)
		return -EOPNOTSUPP;
	if (op->instrs[0].type == NAND_OP_CMD_INSTR &&
	    (op->instrs[0].ctx.cmd.opcode == NAND_CMD_SEQIN ||
	     op->instrs[0].ctx.cmd.opcode == NAND_CMD_ERASE1)) {
		int ret;

		if (!enabled || atomic_read(&errors))
			return -EROFS;
		ret = validate_change(op);
		if (ret || check_only)
			return ret;
		if (op->ninstrs == 5) {
			const struct nand_op_data_instr *data = &op->instrs[2].ctx.data;
			const u8 *oob = (const u8 *)data->buf.out + data->len - 64;

			if (oob[0] != 0xff || oob[1] != 0xff ||
			    (data->len == 64 && memchr_inv(oob + 10, 0xff, 54)))
				return -EINVAL;
		}
		goto validated;
	}
	/* Validate the entire sequence before touching hardware, including scan. */
	for (i = 0; i < op->ninstrs; i++) {
		const struct nand_op_instr *in = &op->instrs[i];

		switch (in->type) {
		case NAND_OP_CMD_INSTR:
			switch (in->ctx.cmd.opcode) {
			case NAND_CMD_RESET:
			case NAND_CMD_READID:
			case NAND_CMD_PARAM:
			case NAND_CMD_STATUS:
			case NAND_CMD_READ0:
			case NAND_CMD_READSTART:
			case NAND_CMD_RNDOUT:
			case NAND_CMD_RNDOUTSTART:
				break;
			default:
				return -EOPNOTSUPP;
			}
			break;
		case NAND_OP_ADDR_INSTR:
		case NAND_OP_DATA_IN_INSTR:
		case NAND_OP_WAITRDY_INSTR:
			break;
		default:
			return -EOPNOTSUPP;
		}
	}
	if (check_only)
		return 0;

validated:
	for (i = 0; i < op->ninstrs; i++) {
		const struct nand_op_instr *in = &op->instrs[i];

		switch (in->type) {
		case NAND_OP_CMD_INSTR:
			writel(CS | ONE | in->ctx.cmd.opcode, regs + COMMAND);
			break;
		case NAND_OP_ADDR_INSTR:
			for (j = 0; j < in->ctx.addr.naddrs; j++)
				writel(CS | BIT(30) | ONE | in->ctx.addr.addrs[j],
				       regs + ADDRESS);
			break;
		case NAND_OP_DATA_IN_INSTR:
			read_data(in->ctx.data.buf.in, in->ctx.data.len);
			break;
		case NAND_OP_DATA_OUT_INSTR:
			write_data(in->ctx.data.buf.out, in->ctx.data.len);
			break;
		case NAND_OP_WAITRDY_INSTR:
			udelay(1);
			if (readl_poll_timeout(regs + RBN, status, status & BIT(2),
					       1, 100000)) {
				pr_err_ratelimited("AXE FLEX R/B timeout %08x\n", status);
				return -ETIMEDOUT;
			}
			break;
		default:
			return -EOPNOTSUPP;
		}
		if (in->delay_ns)
			udelay(DIV_ROUND_UP(in->delay_ns, 1000));
	}
	return 0;
}

/* One chip, serialized by the NAND core. Never reuse the source/ECC buffer. */
static u8 verify_buf[2048];
static unsigned long verified_pages;
module_param(verified_pages, ulong, 0400);

static int write_verified(struct nand_chip *chip, const u8 *buf,
			  int oob_required, int page)
{
	int ret;

	ret = nand_monolithic_write_page_raw(chip, buf, oob_required, page);
	if (ret)
		return ret;
	/* Match the STM verify_buf check before ECC correction. */
	ret = nand_read_page_op(chip, page, 0, verify_buf, sizeof(verify_buf));
	if (ret || memcmp(buf, verify_buf, sizeof(verify_buf))) {
		pr_err("AXE FLEX verify failed page=%d rc=%d\n", page, ret ?: -EIO);
		return ret ?: -EIO;
	}
	WRITE_ONCE(verified_pages, verified_pages + 1);
	return 0;
}

static int attach(struct nand_chip *chip)
{
	struct mtd_info *mtd = nand_to_mtd(chip);

	pr_info("AXE FLEX ID %*ph size=%llu page=%u spare=%u erase=%u\n",
		chip->id.len, chip->id.data, mtd->size, mtd->writesize,
		mtd->oobsize, mtd->erasesize);
	if (mtd->size != SZ_128M || mtd->writesize != 2048 ||
	    mtd->oobsize != 64 || mtd->erasesize != SZ_128K ||
	    (chip->options & NAND_BUSWIDTH_16))
		return -ENODEV;
	chip->ecc.engine_type = NAND_ECC_ENGINE_TYPE_SOFT;
	chip->ecc.algo = NAND_ECC_ALGO_HAMMING;
	chip->ecc.size = 256;
	chip->ecc.strength = 1;
	if (data_rw)
		chip->ecc.write_page_raw = write_verified;
	return 0;
}

static const struct nand_controller_ops ops = {
	.exec_op = execute,
	.attach_chip = attach,
};

static int __init check_tables(struct mtd_info *mtd)
{
	u8 tables[2][256];
	int pages[] = { primary.pages[0], mirror.pages[0] };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(pages); i++) {
		size_t len;
		int ret = mtd_read(mtd, (loff_t)pages[i] * 2048,
				   sizeof(tables[i]), &len, tables[i]);

		if ((ret && !mtd_is_bitflip(ret)) || len != sizeof(tables[i]))
			return -EIO;
	}
	return memcmp(tables[0], tables[1], sizeof(tables[0])) ? -EIO : 0;
}

static int __init flex_init(void)
{
	struct mtd_info *mtd = nand_to_mtd(&flash);
	struct mtd_oob_region ecc, free;
	const struct nand_ecc_props *req;
	int ret;

	if (all_rw)
		data_rw = true;
	if (!request_mem_region(FLEX_BASE, SZ_4K, "axe-flex-ro"))
		return -EBUSY;
	regs = ioremap(FLEX_BASE, SZ_4K);
	if (!regs) {
		ret = -ENOMEM;
		goto release;
	}
	pr_info("AXE FLEX version=%08x RBN=%08x\n",
		readl(regs + 0x144), readl(regs + RBN));
	writel(0, regs);
	writel(BIT(3), regs + MODE);
	udelay(1);
	writel(0, regs + MODE);
	writel(1, regs + MODE);
	writel(0, regs + 0x010);
	writel(CS | ONE, regs + READ_CFG);
	writel(1, regs + 0x104); /* CS0 */
	/* 100 MHz EMI: setup/hold 10 ns, WE->R/B 100 ns, strobes 10/30 ns. */
	writel(0x0a000101, regs + 0x040);
	writel(0x0301, regs + 0x044);
	writel(0x0301, regs + 0x048);

	nand_controller_init(&ctrl);
	ctrl.ops = &ops;
	flash.controller = &ctrl;
	flash.options = NAND_KEEP_TIMINGS | (data_rw ? NAND_NO_SUBPAGE_WRITE : NAND_ROM);
	flash.bbt_options = NAND_BBT_USE_FLASH;
	flash.bbt_td = &primary;
	flash.bbt_md = &mirror;
	mtd->owner = THIS_MODULE;
	mtd->name = "axe-flex-ro";
	ret = nand_scan(&flash, 1);
	if (ret)
		goto unmap;
	req = nanddev_get_ecc_requirements(&flash.base);
	scnprintf(nand_info, sizeof(nand_info),
		  "id=%*phN onfi=%u bits_per_cell=%u required=%u/%u active=%u/%u",
		  (int)flash.id.len, flash.id.data,
		  flash.parameters.onfi ? flash.parameters.onfi->version : 0,
		  nanddev_bits_per_cell(&flash.base), req->strength, req->step_size,
		  flash.ecc.strength, flash.ecc.size);
	pr_info("AXE FLEX BBT pages=%d/%d ECC=%u/%u\n", primary.pages[0],
		mirror.pages[0], flash.ecc.strength, flash.ecc.size);
	if (!!(mtd->flags & MTD_WRITEABLE) != data_rw || flash.ecc.size != 256 ||
	    flash.ecc.strength != 1 || flash.ecc.bytes != 3 ||
	    mtd_ooblayout_ecc(mtd, 0, &ecc) || ecc.offset != 40 || ecc.length != 24 ||
	    mtd_ooblayout_free(mtd, 0, &free) || free.offset != 2 || free.length != 38 ||
	    (primary.pages[0] < 0 && mirror.pages[0] < 0)) {
		ret = -EINVAL;
		goto cleanup;
	}
	if (data_rw) {
		static const u8 id[] = { 0x2c, 0xf1, 0x80, 0x95, 0x02 };

		if (flash.id.len != sizeof(id) || memcmp(flash.id.data, id, sizeof(id)) ||
		    (flash.options & NAND_ROW_ADDR_3) || primary.pages[0] != 65472 ||
		    mirror.pages[0] != 65408 || primary.version[0] != mirror.version[0]) {
			ret = -ENODEV;
			goto cleanup;
		}
		ret = check_tables(mtd);
		if (ret) {
			pr_err("AXE FLEX BBT comparison failed\n");
			goto cleanup;
		}
		if (all_rw) {
			unsigned int i;

			for (i = 0; i < ARRAY_SIZE(parts); i++)
				parts[i].mask_flags = 0;
		}
		parts[4].size = DATA_END - DATA_START;
		parts[4].mask_flags = 0;
		mtd->_block_markbad = NULL;
		mtd->_panic_write = NULL;
		original_erase = mtd->_erase;
		original_write = mtd->_write_oob;
		original_read = mtd->_read_oob;
		if (!original_erase || !original_write || !original_read || !mtd->_block_isbad) {
			ret = -EINVAL;
			goto cleanup;
		}
		mtd->_erase = count_erase;
		mtd->_read_oob = guarded_read;
		mtd->_write_oob = count_write;
		writel(CS | ONE, regs + WRITE_CFG);
		enabled = true;
	}
	ret = mtd_device_register(mtd, parts, ARRAY_SIZE(parts));
	if (!ret) {
		if (all_rw)
			pr_notice("AXE FLEX five MTDs RW, BBT matched and reserved\n");
		else if (enabled)
			pr_notice("AXE FLEX data-only test 04420000..07f7ffff\n");
		else
			pr_info("AXE FLEX read-only ready\n");
		return 0;
	}
cleanup:
	nand_cleanup(&flash);
unmap:
	iounmap(regs);
release:
	release_mem_region(FLEX_BASE, SZ_4K);
	pr_err("AXE FLEX probe failed %d\n", ret);
	return ret;
}
module_init(flex_init);
/* Deliberately permanent until power cycle. */
MODULE_LICENSE("GPL");
