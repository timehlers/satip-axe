/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef AXE_STV6120_PLL_H
#define AXE_STV6120_PLL_H

/* Adapted from set_lof() in tbsdtv/linux_media at 2ce787de9f6e. */
static inline int axe_stv6120_pll(u8 *regs, u32 frequency_hz, u32 bandwidth_hz,
				  u32 crystal_khz, u32 rdiv)
{
	u32 khz, pdiv, vco, scaled, div, cutoff_mhz;
	u64 frac;
	u8 pump;

	if (frequency_hz < 250000000U || frequency_hz > 2300000000U ||
	    !bandwidth_hz || !crystal_khz || !rdiv || rdiv > 8)
		return -EINVAL;
	khz = (frequency_hz + 500) / 1000;
	pdiv = khz >= 1191000 ? 0 : khz >= 596000 ? 1 : khz >= 299000 ? 2 : 3;
	vco = khz << (pdiv + 1);
	scaled = vco * rdiv;
	div = scaled / crystal_khz;
	if (div > 0x1ff)
		return -ERANGE;
	frac = (u64)(scaled % crystal_khz) << 18;
	do_div(frac, crystal_khz);
	pump = vco < 2472000 ? 0 : vco < 2700000 ? 1 : vco < 3021000 ? 2 :
	       vco < 3387000 ? 3 : vco < 3845000 ? 5 : vco < 4394000 ? 6 : 7;

	/* Full RF bandwidth to half bandwidth plus the TBS 5 MHz margin. */
	cutoff_mhz = bandwidth_hz / 2000000;
	if (cutoff_mhz > 31)
		cutoff_mhz = 31;
	regs[0] = div & 0xff;
	regs[1] = (div >> 8) | ((frac & 0x7f) << 1);
	regs[2] = (frac >> 7) & 0xff;
	regs[3] = (regs[3] & 0x88) | (pump << 4) | ((frac >> 15) & 7);
	regs[4] = (regs[4] & 0x80) | (pdiv << 5) | cutoff_mhz;
	regs[6] = (regs[6] & 0xf8) | 0x06;
	return 0;
}

/* AXE: 30 MHz reference, Rdiv=2. */
static inline int axe_if_pll(u8 *regs, u32 khz, u32 bandwidth_hz)
{
	int ret;

	if (khz < 950000 || khz > 2150000)
		return -EINVAL;
	memset(regs, 0, 7);
	regs[5] = 0x44;
	ret = axe_stv6120_pll(regs, khz * 1000U, bandwidth_hz, 30000, 2);
	/* Preserve charge pumps from the two fixed AXE reference banks. */
	if (!ret && khz == 1210000)
		regs[3] = (regs[3] & ~0x70) | 0x10;
	if (!ret && khz == 1680000)
		regs[3] = (regs[3] & ~0x70) | 0x50;
	return ret;
}

#endif
