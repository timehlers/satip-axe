# IDL4K kernel review for release 100

Scope: the active board paths from the Stage 115 STM 2.6.32 comparison,
the six patches in [series](series), and AXE modules. The 6.12.122 build
at a273b31d and d8ac417f have the same kernel tree. This is a static
review with selected binary checks, not a claim of full STM equivalence.
Track hardware validation in the [release checklist](../RELEASE-CHECKLIST.md).

## Receiver idle power: vendor comparison

Jalle's Makefile installs `patches/axe_fe_157.ko` as `axe_fe.ko`
(SHA256 `4e4c11827e1af6aae5672ecbb89b64b72d009c05e49e6c92d52f28e52265868f`).
Offsets below are SH4 .text offsets, not I2C addresses. Static evidence:

* `_fe_standby` (0x50a0) invokes PLL standby before demod standby.
  `_demod900_init` already loops over demods and calls standby at
  0x10b96/0x10bba. Waiting for the first DVB close misses cold idle.
* `_demod900_standby_on` (0xed40) sets STOPCLK1/2 (0xf1c2/3) masks
  0x22/0x0a for even frontends, 0x48/0x14 for odd. Only when both paths
  are stopped does it add 0x10/0x01 and set SYNTCTRL (0xf1b6) bit 7.
  `_demod900_standby_off` (0xec20) wakes shared resources then restores
  path clocks. The RAM experiment also changed ADC/DiSEqC power bits;
  the display dropped five [0.3 W steps](../RELEASE-CHECKLIST.md#power-meter-resolution).
  This does not isolate the effect of the vendor sequence.
* `satpll6120_setup` (0x12694..0x12712) and `_satpll6120_init` (0x12420)
  seed registers 0x09/0x0a with 01/0c and 0b/30 respectively for the two
  chips, with both low channel-enable bits clear. Both path control bytes
  start at 0x50 OR half the configured gain. These are initialization
  values, not verified silicon reset defaults or universal RF routing.
* `_satpll6120_standby` (0x11d40) clears bit (1 XOR (FE index AND 1))
  in 0x0a, preserving other bits. It also sets bits 6:5 to binary 10
  in 0x0b (even FE) or 0x01 (odd FE), preserving gain. Our
  `tuner_program` sets those bits to 01; `tuner_restore` restores only
  0x0a when both paths have closed. `tuner_start` enables both paths.
* `_idl4k_fe_stdby_reset_pin` is registered at 0xc9ac for board suspend
  and wake (legacy mach-idl4k/setup.c), not evidence for resetting a
  pair when one frontend closes.

Next measure 0x01/09/0a/0b on both chips at cold idle and after last
close, then isolate tuner-only savings. Check shared RF routing, peer
continuity and repeated wake before enabling power management by default.

## Five priority findings

* **Idle:** patch 03 forces polling with `cpu_idle_poll_ctrl(true)`.
  This preserves the STM workaround for an unconfigured low-power
  controller. Keep it enabled. CPU idle accounting does not measure power;
  the earlier SSC stress run without RF does not qualify this release.
* **ASC3:** patch 03 bounds transmit waits and checks THE with the FIFO
  enabled, TE otherwise. Early assembly output also has a bounded wait.
* **ILC3:** the empty-interrupt fallback disables the ASC child after
  eight empty interrupts, not the shared parent event 0xa00. Check that
  SSC and Ethernet still make progress under console load.
* **ST40-300 GNBvd67168:** patch 01 keeps the store out of the branch
  delay slot. In the reviewed vmlinux, `__raw_writesl` has the store
  at 81244bb0 followed by `bf` at 81244bb2. Recheck instruction order,
  not absolute addresses, after rebuilding.
* **NAND:** JFFS2 write-buffer verification is enabled. The FLEX raw
  page write path in `modules/axe_flex_ro.c` reads back the 2048-byte
  main area. This is not a full OOB comparison. Keep the separate image,
  ECC and marker checks; an ECC refresh cannot repair JFFS2 node CRCs.

## Remaining differences and dependencies

* **SH4 and DMA (01, 02, 06):** the early CPU check targets the tested
  STx7108 cut, not the full STM family. The build uses periodic 250 Hz
  ticks and PREEMPT_NONE. XP70 output rings are noncoherent. In
  `drivers/idl4k-nim.c`, cached batches split at wrap and synchronize
  cache lines before returning ownership. SH selects the device sync
  hook, not a separate CPU sync hook. Preserve the single XP70 writer
  and purge on handback; do not assume two independent cache flushes.
* **Reset (03):** normal board restart and watchdog expiry are different
  paths. A watchdog marker alone cannot prove the reset cause. Boot
  command-line arming can precede NAND access; configuration read from
  NAND cannot protect its own initial read.
* **Ethernet (03):** GMAC1 registration depends on inherited MAC state
  and MDIO checks. Boot can continue without networking. There is no
  missing patch 04: upstream stmmac uses page-pool RX buffers and
  `napi_build_skb` in this tree. Do not infer integrity from link speed.
* **USB (03):** EHCI/OHCI cover ports 0 and 1. Failure during port 0
  setup can prevent port 1 registration. CP210x, FTDI, PL2303 and CH341
  are built in; absence from lsmod does not indicate missing support.
* **I2C (05):** SSC1 serves the NIM on bus 0. SSC5 on bus 1 is for
  EEPROM random reads at 0x50, not general scanning. The transfer
  timeout is not a bus recovery mechanism.
* **Sensors (07):** the ST hardware RNG is registered with default
  quality forced to zero. Registration alone does not establish entropy.

## Repeat the binary checks

From the project root, set OUT to the build output directory and
CROSS_COMPILE to the SH4 toolchain prefix:

```sh
grep -E 'JFFS2_FS_WBUF_VERIFY|ARCH_HAS_SYNC_DMA|HZ_250|PREEMPT_NONE' "$OUT/build/.config"
"${CROSS_COMPILE}objdump" -d --disassemble=__raw_writesl "$OUT/build/vmlinux"
```
