# IDL4K kernel review for release 100

Scope: the active board paths from the Stage 115 STM 2.6.32 comparison,
the six patches in [series](series), and AXE modules. The 6.12.122 build
at a273b31d and d8ac417f have the same kernel tree. This is a static
review with selected binary checks, not a claim of full STM equivalence.
Track hardware validation in the [release checklist](../RELEASE-CHECKLIST.md).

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
