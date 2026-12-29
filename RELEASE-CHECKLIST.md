# IDL4K Linux 6.12 release gates

Build 102 is pending hardware acceptance. Recheck all hardware
gates on the final image, including a cold boot and restart without TTL.

## Power meter resolution

All wall-power readings in this project, including historical measurements
and firmware comparisons, are displayed in 0.3 W steps. This is the display
resolution, not an accuracy specification. Equal readings can hide a change;
one step does not establish an exact 0.3 W difference or a precise percentage.
The same limitation applies when the meter averages internally.

## Build 102

### Candidate archives

Firmware sources: `a547b36a` (same build inputs as the tested images).
ZIP SHA256:

- USB diagnosis #22: `d15c8485245fd55b98a0a44475a266c07c7463b8b94e382b042035ba4d800d48`
- Standard USB #24: `c3af93c97d4f0c4a05ce9ba8e55e01970f693adc732bbf0af3c464259d1d70ac`
- NAND #26: `30e726f35a91b1b9f7da04c5625bc8d5b3d8460cb3d84d71b7e20cff882547b6`

NAND **.fw** SHA256 for upgrade-fw:
`5837c793518468b8165ac42d12d621f8d222540ab85c173a7b87ed16aaa8aa4c`.

### Acceptance

- [x] Verified archives and manifests. USB diagnostics, supervised NAND
  update, watchdog pause, rearm and feeder checks passed during development.
- [x] NAND #26 booted after targeted refresh. Initial fw1 readback matched
  the image but required two ECC corrections. After refreshing two blocks,
  independent image verification and three reads were clean. A separate
  fw2 correction did not recur. Final pre-reboot scan: all partitions OK.
- [ ] Confirm no USB RAM marker and review the current NAND scan after boot.
- [ ] SCR continuity: four FTA streams, order 3421, 300 s. While FE2
  started, already live FE3 and FE4 lost continuity on USB #12 and NAND
  #26 (three and four client gaps respectively). No later gaps observed.
  A clean USB repeat does not resolve the intermittent startup failure.
  Run `python3 -u axe-acceptance.py RECEIVER --soak-only --soak 300`
  from the matching test archive; require zero gaps and return to idle.
- [x] USB #12: 1/2/4 Scrambled HD streams exercised RT tickets without
  A/V gaps in the 10 s observation windows. Standby and RT rearm confirmed.
  This does not establish a latency bound.
- [ ] Repeat RT load and idle checks on final firmware; verify host fallback,
  opt-out and DVR buffer release after growth. Compare matched input rates.
  Peak PCR lag of 1 s or more fails the live target even without packet loss.
- [ ] Check cold boot and restart without TTL, early console output, recovery
  shell, printk level 4 after network setup and serial stalls during retunes.

After 102: emphasize the failed readback warning on terminals and repeat
it after watchdog cleanup. Keep plain text for logs.

### Build 102 USB power

Reference measurements on USB kernel #6 before the SCR clock change.
SCR setup: SCR input 1, minisatip over HTTP. Two separate runs, each
with 20 s to settle and 10 s of measurement per step. Both runs displayed
9.2 W before streaming and 8.9 W after returning to standby.

| HD streams | FTA (W) | FTA TS (Mbit/s) | Scrambled HD (W) | Scrambled HD TS (Mbit/s) | Difference (W) |
|---:|---:|---:|---:|---:|---:|
| 1 | 14.3 | 7.64 | 14.6 | 5.13 | +0.3 |
| 2 | 15.2 | 24.53 | 15.5 | 12.50 | +0.3 |
| 4 | 18.5 | 40.67 | 19.1 | 29.30 | +0.6 |

No client A/V continuity gaps during the 10 s windows. RT ticket counts
increased under scrambled load only. The differences are one or two
[display steps](#power-meter-resolution) for the whole system at different
TS rates, not a measurement of RT core power or a live latency test.

## After build 100

- [ ] Check the four tuner LEDs against the original firmware. Identify
  their controller and add driver support if needed. Verify each LED
  turns on for its first user, stays on for shared clients and turns off
  after the last user disconnects, including native DVB and standby.

## RC20 cold-start comparison

Known issue, not a release blocker for build 100. Power was removed for
about one minute from the receiver and its shared Unicable LNB. No other
receiver powered the LNB. This was not a controlled temperature test.

- RC20 (.13, SCR input 1, 975/1025/1075/1125 MHz): start FE2, FE1, FE3,
  FE4 about 19.5 seconds apart, swapping ZDF and 3sat on alternate runs.
  Run 1 had three client gaps and five regular DMA gaps on FE1/FE2.
  FE2 was still the only active stream at the first gap (+2.8 s).
  Run 2 had one client and one regular DMA gap on FE2. Runs 3-6 had
  neither, without restarting minisatip. Evidence: kwq0e78h, s34o9l7r.
- Jalle19 on the same receiver: the first run had one client gap on
  FE2 (+2.0 s) and three on FE1 (+4.6 s). Run 2 had two on FE2
  (+1.3 s, ZDF). Runs 3-6 had no client gaps, as on RC20.
  Evidence: o1xyjk1c. The HTTP test cannot verify standby or DMA counters.
- For a client-only comparison on either firmware, run
  `python3 -u debug/axe-2134-http.py HOST` immediately after boot.
  Record the actual SCR mapping and time since power-up for each image.

The observations do not establish a common cause or equal failure rates.
Receiver power supply, board components and LNB behavior remain unverified
hypotheses. A follow-up could compare the same receiver and feed with a
known-good compatible power supply, changing no other variable.

## RC18 first boot

- [x] Host script fixtures: missing and existing settings, read-only and
  failed storage checks, recovery, key handling, RAM source. Mock keygen.
- [ ] Boot the isolated USB rehearsal: verify tmpfs, RAM 20, DHCP, key-only
  SSH, Direct service, and no mounted NAND. Do not tune on SCR with Direct.
- [ ] Verify on disposable JFFS2: persistence across reboot, stable host
  fingerprint, interrupted provisioning and existing CFGVER 15/20 upgrades.

## RC17 four-cable standby

- [x] Simulated SEC and clock transitions: 256 assignments each for
  Direct, fixed Quattro and selective Quattro (debug/axe-idle-faults.sh).
- [x] RC17 USB Direct, 16 dB: FE1 reopen, shared FE3, FE4 close/reopen
  and band/polarization changes, four streams for 300 s and 3/3 ARD starts
  passed without client CC gaps. FE3 alone with FE1/2/4 parked and repeated
  full standby with all feeds and tones off verified from driver state.
  Evidence on olcay: /tmp/axe-acceptance-nncvmxw2.
- [x] RC17 Direct: 50/50 cycles each in orders 2413 and 2431, no baseline
  or client CC gaps in 760.2 s. FE2 and FE4 stayed live throughout.
  Evidence on olcay: /tmp/axe-2413-z7kywmlm.
- [x] Direct after 100 HTTP cycles: standby=Y, standby_fault=N, open_mask=0,
  parked_mask=13 (individual paths before global standby). All voltages and
  tones off in driver state, 1471 PID adds/removes balanced, no push failures
  or bad/full ring events. DMA CC monitoring was disabled.
- [ ] Quattro: same suite with fixed feeds, then optional plane PM on
  compatible wiring. Verify shared HL survives retunes and last-user close.
- [ ] Confirm power separately when a meter is available. Register readback
  and SEC requests are not measured voltage or wattage.
- [ ] SCR/JESS regression on stock RC17. Retain the RC16 UB5 investigation.

## RC16 hardware gates

- [ ] Stock RC16 .13, SCR input 1, FE1 UB5 1175 MHz: reopen, sharing,
  zapping and 540 s quad passed. Single ARD startup series stopped on
  run 4/40 at +4.352 s, packet 16524, PID 0x13ed CC 15->4.
  Client observation only, before the 8 s sample. Evidence on tim-host:
  /tmp/axe-acceptance-ei650n1m/ard.ts.
- [x] Stock RC16 .13 UB5 follow-up: 40 standalone starts with DMA CC
  enabled, then a separate comparison (20 off, 20 on), no client gaps.
  Quad-first run /tmp/axe-ard-dma-e60o_lf_: 540 s quad with DMA CC off,
  verified standby, 40/40 ARD starts with DMA CC on. No client gaps,
  33 DMA startup events, no post-start gaps or header errors. Standby
  verified and dma_cc=N restored. Not a reproduction of the full suite.
- [x] Stock RC16 .13 UB5 full acceptance repeat, SCR slots 4,1,2,3:
  reopen, sharing, zapping, 540 s quad and 40/40 ARD starts passed with
  no client CC gaps. Run 8 ended with 156 trailing bytes. The earlier
  gap did not recur; its cause remains open. Evidence on tim-host:
  /tmp/axe-acceptance-5748cy1_.

- [x] RC15 RFAB RAM probe only (.3, SCR input 1, slots 0,3,2,1):
  5 verified standby starts and 20 alternating HTTP cycles (10 each).
  No client gaps or post-start DMA gaps; DMA startup events tracked separately.
  Idle/A/AB/B: 9.2/14.6/15.5/15.2 W. C/D at 15.2 W were measured
  with the earlier RF-only probe, not the combined image.
- [x] Stock RC16 (.3, SCR input 1, slots 0,3,2,1): 5/5 first starts
  from verified standby, then 100 alternating HTTP cycles in 808.6 s
  (50 each for 2413 and 2431). No client CC gaps. HTTP cycles alone
  do not verify physical standby or DMA continuity.
- [x] Stock RC16 .3 staggered 2413: FE1 client released with FE2/3/4 live.
  No client gaps, post-start DMA gaps or header errors. DMA startup
  counts 1/2/1/0. Final interval: FE1 DMA delta zero, lock=f retained;
  not proof of physical FE1 standby.
- [x] Stock RC16 .3 SCR input 1: all five idle readings 9.2 W;
  B/C/D/A/AB 15.5/15.2/15.2/14.6/15.5 W. ABCD 18.5 W at 37.93 Mbit/s
  (single observation; RC15 pair without RF trimming: 19.4 W at 37.36 Mbit/s).
- [ ] Optional, not a release blocker: investigate FE1-only power on .3.
  Both the RC15 RFAB RAM probe and stock RC16 displayed 14.6 W versus
  14.3 W on Jalle19 (one display step). TS rates differed; confirm
  under comparable load before changing pair power. Preserve peer continuity.
- [ ] Stock RC16: verify SSC1 hard IRQ, watchdog and dma_cc=N.
  Verify halt/reboot wait for service control and detach storage cleanly.
- [ ] Test alternative SCR inputs, JESS, native clients and Direct/Quattro.
  Full direct-mode standby remains pending.

## RC15 hardware gates

- [ ] Trace peer lock loss, gate close/reopen, PID removal, discarded
  batches and DMA CC errors against the first 2413 client gap. A removed
  PID may stop producing packets without incrementing discarded. A remap
  or discarded batch resets CC history. Use debug/rc15-gate on .3 only.
- [ ] Separately reproduce same-adapter PID churn/reordering. Compare
  XP70 slot reuse with vendor SlotResetState (0x4ef80), conditional
  SlotTPSync (0x4e1e0) and TPEntryInitialise (0x50000). Verify sync
  address and completion before writing any live slot state.
- [ ] Compare per-path DMDISTATE and shared OUTCFG during peer tune
  against vendor stop_tsoutput (0xe4a0) and activate_tsout (0xe400).
  Capture both active paths; single-path OUTCFG is not a dual-path target.

- [x] RC14 A+B RAM power comparison on .3 (not a stock RC15 run):
  idle/A/B/C/D/AB/ABCD 9.2/14.3/15.2/15.2/14.9/15.8/19.4 W.
  Jalle19 idle 9.5-9.8 W, loads 14.3/15.2/15.2/15.2/15.5/19.4 W
  across two sessions. No three-client reference.
- [ ] Investigate A+B tygbaiaz: two client CC gaps on FE2 PID 6110
  at +327 ms after adding FE1 in cycle 1; cycles 2-100 clean.
  Repeat first cycles from verified standby separately from rapid switching.
- [ ] RC15 USB: check watchdog, standby, peer continuity, alternate cycles
  and FE1 close with peers retained. Recheck non-default SCR masters,
  JESS, native per-FE SCR and Direct/Quattro before release.

## RC14 hardware gates

- [x] .3 SCR input 1, slots 0,3,2,1: RC14 alternate wz5bnshd 0/100
  affected, final standby Y, open_mask 0. Isolated FE1 client close
  7kke4stv: peer continuity OK, lock=f, no further FE1 packets in steady
  interval. Not evidence of physical master standby.
- [x] Stock power baseline: .3 RC14 idle 9.2-9.5 W, A/B/C/D alone
  14.6/15.8/16.4/16.1 W, AB 15.8 W, ABCD 19.4 W. For comparison see RC15; channel and TS rate differ between frontends.
  Vendor axe-fe-vendor-i2c.log:129-136 STOPCLK=7a/1f SYNTCTRL=a2,
  :158 SCR send, :168-169 wake SYNTCTRL=22 STOPCLK=48/14,
  :199 tuner power+PLL. This proves ordering for one start only.
  axe_fe_157.ko .text ed80-ee1a: when both paths stopped, set shared
  clock bits 10/01 and SYNTCTRL bit 80. Compare separately: avoid
  preactivating an untuned master RX (retain SEC and RF routing), then
  test paired demod standby. Verify continuity when adding master later.
- [x] SCR .3 slots 0,3,2,1: Jalle19 and RC13 clockpark RAM each showed
  0/100 affected HTTP cycles (50 each 2413/2431). Stock RC13 had gaps
  in 5/6 completed cycles, then a FE4 stall in cycle 7. HTTP cycles
  do not prove physical standby. These results are not RC14 passes.
- [ ] RC14 USB: verify cold boot, active watchdog, SCR slots, 100 alternate
  cycles and final standby. Repeat isolated FE1 close with peers held
  beyond adapter timeout; check lock, PID release and continuity on reopen.
- [ ] Check 27.5 MSym/s DVB-S cold acquisition, DVB-S2, other DVB-S rates,
  JESS, native per-FE SCR, non-default master and Direct/Quattro.
- [ ] Measure settled 0/A/AB/ABCD/0 and C/CD/C on .3. No sustained
  increase over original within meter tolerance. Check halt/reboot
  after streaming with no open writers; confirm DVB unload and next boot.

## RC13 working list

Checked experiments mean measured, not fixed. Use the RC8 disposition
and later revisions before reopening historical RC5 findings.

- [x] Host regression: RC13 frontend, cached minisatip c810d6f with
  all five package patches, vendor I2C log and axe_fe_157.ko. 37/41
  groups passed. Same exceptions as RC12: pids-all and isi (minisatip),
  idle-faults and faults (injected failures). Track separately.
- [ ] DVB-S acquisition: compare allon vs cold on .3. Record FE1 RTL
  lock time, retries and FE2 status wait even when no CC gaps occur.
  A timeout or stalled peer is an incomplete run, not a continuity pass.
- [ ] Peer continuity: repeat 2413 with isolated FE1 close on .3.
  Compare client and DMA gaps at start, steady state and close, then
  verify final standby and restore. Retest stock settings before release.
- [ ] Single FE1 DVB-S2 on .13: alternate DMA monitoring off/on on UB5
  without restarting the service. Keep initial DMA-only jumps separate
  from client loss. The RC12 four-stream soak below is not this A/B test.
- [ ] Candidate: repeat shared clients, reopen, zapping, four-stream
  soak and standby cycles. Cover SCR, JESS, Direct and fixed planes
  separately; check native DVB ownership outside HTTP. Keep unavailable
  setups in [hardware coverage gaps](#hardware-coverage-gaps-non-blocking).
- [ ] Finish [platform and release checks](#still-required) on the
  selected image. Identify hardware by MAC, not the reused .13 address.

## RC13 SCR timing

- [x] Jalle19 build27 pins minisatip v1.3.57. src/axe.c:446-456
  records SCR/JESS users on the input (default adapter 0). The standby
  callback free_axe_input (821,839) only releases the departing user's
  bit. axe_close (738-779) stops/resets the departing FE but skips
  FE_FRONTEND_STANDBY on inputs still in use. axe_fe_157.ko fe_ioctl
  .text 224a-2260 dispatches 0x40046f5b to the callback at +28
  (86f0-86f6). This is not a fixed delay in fe_release.
- [ ] SCR 2413: peers 2/3/4 retain mask 0xe on input 1 after FE1
  leaves. RC13 minisatip-axe-standby.patch requests park:0 immediately
  on last FE1 client. Keep immediate park for RC13 stress tests only.
  Protect the shared input until last dependent release; check CC and
  watts, including peers closing
  first and non-default master. No inference about start gaps or actual
  vendor register state from the ioctl policy alone.
- [ ] Release: match Jalle19 SCR/JESS adapter lifetime. Release client
  and PID ownership immediately, but park on adapter close, not last
  SID removal. Respect minisatip's adapter timeout (default 30 s; zero
  disables timeout). Reopening before expiry must prevent stale parking.
  Verify peer continuity both on rapid warm reopens (~6 s) and across
  confirmed park/wake cycles after timeout. Check final standby and
  compare settled 0/1/2/4-stream power with Jalle19.

- [x] Vendor probe HWadV5t7: 63 readback 4ec40a4e -> 8ec40a8e ->
  4ec40a4e, restore_rc=0. FE4 gaps persisted.
- [x] .3 timing GVz80rAK, SCR 0,3,2,1 order 2413 swapped: 109 events,
  none lost. Relative to FE1 13 V write completion, unpark +0.101 ms,
  search +6.860 ms, FE4 video gap +12.746 ms, FE1 first PLL write
  +17.679 ms, FE4 audio gap +19.837 ms. DMA detection times, not RF
  timestamps. Separate 13 V return from FE1 wake with a 250 ms pause.

- [x] .3 pause JJcote22: FE2 gap 21.934 ms after FE1 unpark began,
  7.718 ms after first PLL write marker. Wake eWhlIDpz: FE4 PID 6510
  gap 16.259 ms after FE1 unpark began, 9.956 ms into post-wake wait,
  250.233 ms BEFORE PLL write. Second FE4 video gap 10.829 ms after
  FE3 unpark began, 8.411 ms before PLL write. 114 events, none lost.
- [x] Compare adc RAM probe with wake: preserve ADC_PON on per-path
  park/wake, same clocks, I2C transactions and both FE1 waits. Check
  FE1/3 ADC readback, client and DMA counters; a single pass is not proof.

  ADC runs: h61RCcjV FE1 timeout and FE2 gaps; VcnmB84a clean;
  DdAKC6J5 client PASS but FE2 DMA gap 6.849 ms after FE1 park began
  during teardown; 1BgDQv8t FE4 client and DMA gap 12.138 s after FE1
  search success. Test isolated FE1 close with peers still streaming.

  JiiVcUee: isolated FE1 close clean; FE2 client/DMA gap on FE1 start.
- [x] RAM-only compare.py: alternating ADC/match pairs with isolated FE1
  close. Match tests paired clock writes without ADC switching, P1 power
  bursts for sibling transitions, immediate PLL polling, 30/38 MHz
  quantized widths for 22/27.5 MSym/s and SEC waits without probe pauses.
  Not stock vs stock or an exact vendor clone. Keep shared synthesizer,
  RF routing, full standby, demod search and recovery safeguards intact.

  0uwf7eml: ADC and match each clean 2/5; FE2 DMA gaps at FE1
  start/close respectively 5/1 and 3/5. No clear advantage.
- [ ] SCR .3 allon RAM test: RC13 tuning without per-path parking,
  order 2413 swapped, isolated FE1 close, verify whole-board standby.
  gvs_c08j: first clean, second FE4 3sat stalled during FE1 RTL startup
  (first FE1 search 3999 ms). No CC gap detected; no isolated close
  reached. Full standby and RC13 restore confirmed. Check client block
  interval, PID ages, FE4 DMA progress and lock contention separately.
  6u79xvwx: RTL timeout, three unsuccessful blind searches (2858,
  3980, 2880 ms), FE2 status waited 2767 ms. FE2/4 clients clean.
  Standby and restore OK; isolated close not reached.
- [x] RC13 cold RAM probe: same allon settings, separate STV0900 provider
  for known DVB-S 27.5 MSym/s cold acquisition. Compare first success,
  retries, status waits and continuity. No change to sec_lock scope.
  .3 axe-compare13-_npqrda6: 5/5 clean client and DMA, one FE1 search
  each (166.7-195.3 ms, mean 182.6 ms). Max logged FE2 wait 210 ms.
  Does not establish gap causality or power parity.
- [x] Repeat five times with coldpark: same search and tracing, stock
  RC13 per-path power management, isolated FE1 close and full standby.
  gc4kkpan: 1/5 clean. One FE1 search each (181.0-201.7 ms).
  Five client gaps; DMA: FE1 close affected FE2 twice in each of runs
  1 and 4; FE1 start affected FE2 in run 3 and FE4 twice in run 5.
- [x] Alternate tunerpark and demodpark on .3 with the same search.
  These split probes are diagnostic only; measure power on the candidate.
  k73spgq4: tunerpark 2/5 clean (FE2: one DMA gap at FE1 start,
  three at FE1 close in two runs); demodpark 4/5 clean (one FE4 DMA
  gap at FE1 start). All ten FE1 searches succeeded first try.
- [x] peerpark: hold the configured master from first search until the
  last command is released. Check FE1 logical close with peers 0xe,
  individual peer parking, full standby and stock restore. Experimental
  preactivation, not a confirmed replica of vendor power sequencing.
  ujzuzs8c: 4/5 clean. All five FE1 starts and isolated closes clean,
  logical_close 14 14, master_release 0 0, lost=0, full standby and
  stock restore verified. Run 03: one client gap on FE4 3sat PID 6510.
  FE4 DMA jumps at 69186.307/69186.328 ms (PIDs 6510 and 18), first
  10.425 ms after FE3 wake marker, 4.720 ms after search entry and
  5.803 ms before first FE3 pll_write. DMA detection is not RF timing.
- [x] FE4 live, add FE3: axe_fe_157.ko .text 11e50/11e6c/11e74
  selects bank 1 XOR (id & 1). When both enable and control change,
  FE3 (id 2, P1) writes 10 bytes including start address 0x0a
  (11f92..11fc0, 1205e, 12088); FE4 (id 3, P2) writes 2 bytes at
  0x0a then 9 at 0x01 (12180..121ac). Standby likewise groups P1
  power/control (11daa..11dc4) but splits P2 (11dee..11e06).
  RC13 peerpark writes and verifies 0x0a before writing 0x0b..0x12
  on P1 wake. Demod wake masks match (FE3 22/0a, FE4 48/14 hex),
  but vendor ec86..ecaa writes SYNTCTRL then paired STOPCLK1/2;
  RC13 restores STOPCLK2, STOPCLK1 and ADC separately.
  0uwf7eml: all five match probes logged FE3 pll_write_reg_power
  11 181 (0x0b, prior power 0xb5 -> 0xb7), no FE3/4 gaps. Multiple
  changes, not a vendor capture or isolated evidence of a fix.
- [x] .3 burstpark hlb7d4an: 4/5 clean. Run 04 FE4 jumps on PID
  6510 and 18, lost=0. First DMA gap 13.297 ms after FE3 wake marker,
  7.487 ms after search entry, 9.768 ms before pll_write_reg_power
  11 181. The later combined write cannot explain this event.
- [x] clockpark: retain burstpark, pair STOPCLK writes and leave ADC_PON
  unchanged on individual park/wake. Check FE3 clock markers and FE4 CC.
  96v6e7e1: 5/5 clean client and DMA, one FE1 search each (178.8-214.3 ms).
  Not proof of a fix. Compare Jalle19 Build 27 using HTTP only, order
  2413 with FE2 ZDF, FE4 3sat, FE1 RTL, FE3 ARD. Allow 45 s after
  closing FE1; no direct confirmation of standby or DMA from HTTP.
- [ ] Trace actual STV6120 path_power writes before tuner_program and
  STV0900 wake separately on FE3 with FE4 live. Do not infer the
  responsible chip from pll_write timing alone.
- [ ] Release gate: no increased wall power vs original driver beyond
  meter tolerance under matched loads. Include partial loads, C/D first,
  sibling close and return to idle. All-on probes are diagnostic only.

Original axe_fe_157.ko (MD5 c59df74ffcec2bf240cf0c2efa1f2535), SH4
.text offsets. These are requested delays, not wall-clock measurements:

- c6a0 voltage: 10 x udelay(1000) after LNB call. 10f80 DiSEqC:
  FIFO full retries in 15 x 1 ms steps; ea40 empty check up to nine
  15 ms waits. Userspace ordering and delays are separate.
- 5bd4 standby(0) -> 50a0 -> ec20: SYNTCTRL then STOPCLK1/2 pair.
  ed40 standby on also uses clock/synth registers, no ADC_PON toggle
  in these routines. RC13 rx_power wakes STOPCLK2, STOPCLK1, ADC_PON.
- 5c5e tune -> 4e80: standard, TS output, FEC, 4cc0 -> 11e40
  tuner programming, symbol rate, inversion, 10000 search. No thread
  timeout between these callbacks. Matrix ca80 -> 11b20 is separate;
  its timing relative to the tune cannot be inferred from this chain.
- bde0 polls (status & 7) == 1 against jiffies + 200, no fixed sleep.
  Search has msleep(1) and msleep(3) sites (10060/10196 and 100b6).
  5cc2 sets the thread wait from tune state after tuning, not before PLL.

## RC13 DMA continuity

- [x] Host: 148992 batch cases (monitor off/on), PID ownership, ring
  boundaries and report forwarding. No intentional tune delay or extra
  demodulator reads. This is not the RC12 two-PID logging probe.
- [ ] Keep dma_cc off by default pending hardware comparison. On the same
  RC13 USB boot, alternate N/Y before otherwise identical FE1 UB5 starts.
  Keep minisatip and the module loaded. Record client gaps separately
  from startup and later DMA jumps. Do not infer a fix from 100/100.
- [ ] Compare N/Y with four steady streams at similar TS rates: measure
  CPU busy and XP70 worker CPU over equal intervals, check cc_packets
  deltas per adapter, client continuity, full and push_failures.

- [ ] RC13 USB .3 SCR 0,1,2,3: 600 s four streams, N/Y/Y/N windows
  of 120 s. Off/on means: busy 45.64/46.21%, XP70 5.33/6.77%,
  minisatip 36.04/35.21%, DMA 42.99/43.86 Mbit/s. No DMA jumps
  or header errors in monitored windows. Client FAIL before monitoring:
  FE3 ARD video +2.5 s, FE4 ZDF video/audio +1.3 s while FE2 starts.
  Repeat with monitoring enabled before FE3. Evidence on tim-host:
  axe-dma-cpu-54if3yw2 and axe-acceptance-496tpme0.

- [ ] RC13 .3 SCR staggered 3421, axe-dma-cpu-3kwkmub7: FE3 and FE4
  steady before FE2. Adding FE2 at +42.0 s coincided with FE3 video
  CC gap at ~42.3 s and two FE4 video gaps at ~42.5 s. DMA deltas
  0/0/1/2 excluding first four packets per PID. No later gaps on FE1
  start or steady windows. Compare 3412 with unchanged station mapping.

- [ ] RC13 .3 SCR 3412 (_8s6xvad): FE4 ZDF client jumps on FE1 and
  FE2 starts, one each (DMA 1 and 2). 4123 (cfd56jgw): FE4 clean at
  FE1 and FE2 starts, one client jump (DMA 2) on sibling FE3 start.
  Steady windows clean. Check station versus FE/user-band dependence.

- [x] RC13 .3 SCR 0,3,2,1 order 2413 swapped, read probe vCJ8SURM:
  60 reads 8df00a8d and 63 reads 4ec40a4e at attach and before/after
  stock startup. These are not write images. FE1 start coincided with
  FE2 and FE4 client gaps (DMA 1 and 2). Not confined to chip 63.
  Compare vendor burst on 63, verify restore separately from module reload.

- [x] RC13 vendor probe HWadV5t7, same 2413 setup: FE4 3sat video and
  audio jumped at +20.6 s during FE1 start (2 DMA jumps). Stock module
  reloaded; raw all file confirmed 63 restored to 4ec40a4e, restore_rc=0
  despite the host awk error after collection.

## RC12 hardware test baseline

- [x] .13 RC12 SCR 4,1,2,3, axe-rc12-4tyugrpz: four steady streams
  for about 5.5 h, manually stopped (last progress 19671/28800 s,
  not an eight-hour PASS). All sampled locks f, no client gaps reported.
  MemAvailable 127032 -> 127016 KiB, then 163564 KiB after stop.
  Same minisatip PID 26013, feeds released (50 adds/50 removes),
  volts/commanded/lock zero. No push failures, bad or full counts.
  Discards 0 before stop, then 12/84/68/52, consistent with teardown.
  Hardware standby flag not sampled. Repeat full duration on final image.

- [x] STX7108 CUSTOM ONESHOT performs one search per explicit tune,
  with no automatic status polling, retries or frontend events. Host
  model checks explicit status, retune and switching back to normal.
- [x] /proc/axe_flow includes the XP70 push_failures counter. Acceptance
  requires zero from the first sample through final idle, independently
  of LIVE rc. Transport teardown retains its own safety checks; a packet
  loss alone does not force a cold restart. No CC root cause inferred.
- [x] 2026-12-19 RC12 USB on .13, SCR input 1, slots 4,1,2,3 (FE1 UB5):
  `python3 axe-acceptance.py 192.168.1.13 --starts 40 --soak 540`.
  PASS userspace, three FE1 reopens, shared FE3, FE4 reopen, FE1 zapping
  with three peers, four streams for 540 s and 40/40 ARD starts (TSID 1019).
  No CC gaps reported. Run 29 ended with 136 trailing bytes.
  Evidence on tim-host: /tmp/axe-rc12-dilsw4ze.
- [ ] Same RC12 SCR setup, second run: shared/zapping and four streams
  for 540 s passed. FE1 ARD 29/40 failed at +3.559 s, packet 23665,
  PID 0x13ed, CC 10 -> 7. Across both runs 68 completed starts, one
  failure, 11 not attempted. No in-stream sample for the failed start
  (first poll at 8 s). Evidence: /tmp/axe-rc12-r3mg99lh/ard.ts.
  Copy: ard-rc12-r3mg99lh.ts. Audio PID 0x13ee jumps CC 13 -> 15
  at packet 23671. In the PES starting at packet 22984, audio frame
  headers occur at offsets 14, 782, 1550, 2134 instead of 2318 for
  the fourth header: 184 payload bytes missing. Video loss is 12
  modulo 16, not an exact count. Neither jump signals discontinuity
  or TEI. Correlate demodulator BBF/UP counters and DMA-side CC with
  client CC in the same tune epoch before attributing the loss.
- [x] RC12 RAM probe, FE1 ARD UB5, axe-rc12cc.CESyVG8K: 40/40
  client captures clean. All 2318 status samples locked, BBF/UP zero.
  29 starts had a DMA-only CC jump on video packet 2-4, 22-31 ms after
  search success, after boundary opening and before the first logged PAT.
  In ard-02.ts neither logged video signature occurs; the first audio
  signature matches packet 18. This does not explain the +3.559 s gap.
- [x] Two more RC12 RAM probe series on .13 (axe-rc12cc.Aj7GKJ8T,
  axe-rc12cc.KXyxQMqI): 40/40 clean client captures each, 25 and 28
  DMA-only warnings. Across all three series: 120/120 client captures
  clean; 82 video CC jumps at PID 0x13ed packet 2/3/4 (24/35/23).
  Not a stock acceptance result: the probe adds four I2C transfers
  before publishing stream_locks after search, repeats reads on status,
  and adds DMA continuity checks. No causal timing effect established.
- [x] RC12 DMA-only RAM probe on .13, FE1 ARD UB5, 20 s each,
  /tmp/axe-rc12dma.Cr1bpZyd: 100/100 client captures clean without
  added demodulator reads. 74 starts with 76 DMA warnings: 73 video
  (packet 2/3/4: 24/26/23), 3 audio (packet 2, runs 53/75/99).
  Runs 75 and 99 affected both PIDs. Stock RC12 restored. Combined
  probes: 220/220 clean client starts; stock gap remains unexplained.
- [ ] Check intermittent CC gaps over longer operation on the same image.
  Exercise native ONESHOT separately; HTTP does not test it.

## RC12 software review

- [x] Host audit rerun against RC12 frontend tree and the cached minisatip
  revision with all five RC12 patches: 37 groups completed, four nonzero
  exits as previously recorded. Keep pids-all and isi (minisatip) and
  idle-faults and faults (injected failures) open. Not a clean sweep.
- [x] Host checks: CFGVER 15/20 preview, startup opt-ins, gain, SAT>IP
  modes, isolated playlist, scheduled NAND health, maintenance locking,
  simulated NAND repair and upgrade, image rejection and FW1 script.
  Existing RC12 USB archive matches its checksums and passes the USB
  image/marker check. No NAND write or receiver access during review.
- [ ] Include the updated report in the next build. Recheck on SH4;
  the frozen RC12 image does not contain these report changes.

## RC11 native DVB and transport

- [x] Host models: inversion selection and readback without overwriting AUTO
  on retry, default PLROOT and DVB-S2 Gold codes on all four paths. No
  DSS advertised. Supersedes the corresponding RC5 observations below.
- [x] Optional board per-fe: fixed SCR/JESS slots, one shared physical
  output, competing voltage requests rejected, owner released on close.
  Existing board and minisatip modes retain master-only commands.
- [x] Retry last DVR flush on first reopen if reader was busy or partial.
  Do not purge shared recordings. Consistent live DMA overruns discard
  one channel's backlog and resume; invalid cursor or final drain still
  fails. Lost packets are not recoverable. Host models only.
- [ ] Run the RC10 procedure below with RC11 USB and matching scripts.
  Separately check native FE ownership, alternate master, nonzero Gold
  and forced inversion with suitable equipment. HTTP does not cover them.

## RC10 lock timing and shared supply

- [x] Host audit: 34/38 groups completed successfully. Remaining nonzero
  groups: pids-all and isi (minisatip), idle-faults and faults (injection).
- [ ] Boot RC10 USB, leave other clients stopped and run from tim-host:
  `python3 axe-acceptance.py 192.168.1.13 --starts 40 --soak 540`.
  This tests HTTP reconnects, tuner combinations, zapping, steady streams
  and standby wakeups. It cannot force a fade or measure supply voltage.

## RC9 queue ownership

- [x] Supersedes four RC8 queue observations below in host models.
  Last RF feed stop advances the adapter delivery epoch. The worker must
  disable filters and see a stable empty ring before reopening. Immediate
  same-PID reopen forwarded the old batch on 0/4 adapters (was 4/4).
  Fresh packets and the three peer adapters still pass (axe-ring-audit).
- [x] axe-dvr-overflow: EIT stop/restart no longer removes unread DVR data.
  With an EIT or private tap remaining, the next first DVR feed drops an
  aligned unread tail. Other DVR owners prevent that flush. Busy, partial
  and error buffers retain the existing safeguards. This does not isolate
  individual PIDs in a shared queue or clear private section buffers.
- [ ] Run the acceptance suite below. Three FE1 HTTP sessions check balanced
  PID counts without waiting for standby between them. SSH sampling cannot
  establish sub-poll timing. On a dedicated, externally tuned adapter run
  axe-dvb-mixed separately (intentional overflow, no minisatip). Verify
  retained-filter retunes and CC continuity on real hardware.

## RC8 disposition of the RC5 driver comparison

The 149 items from Frontend comparison through Transport comparison
include observations and overlapping tests. Bold prefixes give current
disposition; the text and checkboxes after them record the historical
experiment, not current failure counts.

| Items | Prefix | Current status |
|---:|---|---|
| 45 | 08, 09, 10, SEC, NIM, launcher, board mode | Changes in kernel/patches, kernel/drivers or rootfs, checked in host models; pending hardware |
| 5 | partial | Only the named part addressed; other subcases remain |
| 23 | open | Unresolved behavior, native client test or policy decision |
| 32 | RF | Need physical measurements before changing vendor-specific constants or timing |
| 15 | defer | Generic minisatip or injected fault paths, outside normal hardware operation |
| 29 | baseline | Earlier measurements or controls, not fixes |

RC8 adds verified matrix reuse (0/3 redundant same-plane writes in the
model), explicit native board startup and a stop guard, and preserves
the first restore error on SCR shutdown. Test with axe-routing-audit.sh
and axe-service-disable.sh. The shutdown error precedence is source-reviewed
only. RC8 still shows 24/64 extra RF enable masks after sibling close.

Prioritize retained same-PID data after immediate reopen (4/4 in ring
model), old data with EIT still held, and native client ownership. Never
flush a shared stream solely because one client closes. Cold search at
1 MSym/s still requests 28.5 s of polling; verify weak reception before
shortening it. Repeat the RC7 hardware procedure below on RC8, including
the controlled UB5 comparison. No attribution or fix for the CC gaps yet.

## RC7 integration

- [x] Host models: SEC repeats, FIFO, SCR/JESS T=0 and peer close,
  RF/memory feed isolation, PID lifecycle, section restart, DVR overflow
  and short reads, service stop/retry, carrier conversion, blind steps,
  FEC polling, status and statistics. These supersede older model results
  below; they do not prove weak-signal performance or CC continuity.
- [ ] Outstanding diagnostics: pids-all and isi (generic minisatip),
  idle-faults and faults (injected bus/callback failures). Keep these
  visible in the aggregate audit. Do not treat it as an all-green run.
- [ ] Boot RC7 USB. From tim-host with Python 3, curl, key-based SSH and
  four idle Astra FEs, run `python3 debug/axe-acceptance.py HOST`.
  From the extracted test archive omit `debug/`. No driver swaps,
  service restarts or configuration changes. Repeat separately on SCR,
  JESS, Direct and Quattro. The latter two require all four inputs.
  Check samples.jsonl and streams.log in the printed directory.
  For the long run append `--starts 40 --soak 86400` (seconds).
- [ ] Still manual: real signal loss/reacquisition, native DVB filters
  with minisatip stopped, alternate master wiring, multiple satellites,
  cold boot, watchdog and external wattmeter. Do not infer these from HTTP.

## RC6 priorities (historical)

- [x] Recovery: STX7108 CUSTOM worker and AXE status gate. Run
  `sh debug/axe-custom-retry.sh out/linux-6.12.122-axe/drivers/media/dvb-frontends`
  after prepare. P1/P2 x SCR/Direct/Quattro: automatic recovery before
  retry avoids an extra search and DVR cut. Explicit retunes still search.
  Success followed by zero status retries after 500 ms (5/5 subsequent
  ticks). Failed search plus late lock no longer replaces requested IF/SR.
  These assertions supersede the corresponding RC5 observations below.
- [x] Launcher: test-satip-modes.sh covers repeated -q in order and rejects
  duplicate SCR/JESS centers including PINs. axe-service-disable.sh passes
  stop, check-stop and restart with MINISATIP=no and a simulated daemon.
- [ ] First hardware gate: boot USB, confirm 100-rc6-21504, check standby
  and run `python3 debug/axe-direct-quad.py HOST --stability` on four
  available Astra tuners. Observe automatic recovery during a controlled
  fade separately; HTTP tests neither induce loss nor verify standby.
- [ ] Continuity gate: repeat axe-stream-series.py with identical UB5 and
  timing. Run axe-direct-quad.py HOST --soak 86400 with separate memory,
  watchdog and power observations. No claim that RC6 fixes CC gaps.
- [ ] Next fixes: same-value SEC calls, native DVB feed lifetime and
  service restart interlocks. Require peer continuity before merging
  routing or power changes. Keep unverified vendor PLL/filter differences,
  multi-satellite reporting and generic minisatip work separate.

## Earlier hardware gates

- [ ] RC5: verify normal USB respects WATCHDOG_RUNTIME; diagnostic USB
  reports active runtime WDT and increasing pings. Check SSH log replay,
  heartbeat, reconnect after normal reboot and STV6120 77/53 reload.
- [ ] RC5: verify optional netconsole.ko with a /dev/kmsg test and
  extended UDP receiver. net/core/netpoll.c polls NAPI even without ndo_poll_controller.
  Verify stmmac TX under fault conditions on a locally recoverable box.
- [ ] Ramoops: PSTORE is disabled. The 256 MiB at 0x70000000 have no
  dedicated crash buffer. Reserve memory before allocation and verify
  retention through watchdog reset and U-Boot before enabling it.
- [ ] RC4 USB: verify standby after last close, wake and peer continuity
  with SCR and JESS, including C/D first. Compare with the idle2 RAM
  trial on .3 (9.2-9.5 W idle). Check Direct and Quattro separately;
  per-path parking is for shared SCR/JESS only.

## Frontend comparison (RC5, open)

Run all local frontend diagnostics without touching a receiver:

```sh
sh debug/axe-host-audit.sh \
  out/rc120/out/linux-6.12.122-axe/drivers/media/dvb-frontends \
  out/rc2/out/pkg/minisatip.AiCQL8/minisatip/src \
  ../../axe_debug/axe-fe-vendor-i2c.log \
  ../../release/patches/axe_fe_157.ko
```

Use the corresponding patched source directories on other builds. RC5
baseline: nonzero exits for repeat, userbands, feeds, pid-lifecycle, pids-all, restart, overflow, carrier, search, blind, retune, isi,
stats, idle-faults and faults; the runner continues after
each finding. Completion of a comparison does not imply vendor parity.
The native mixed-filter hardware test is compiled only.

- [ ] **RF: vendor comparison** axe-dvbs-track-edges.sh: cut 3 DVB-S blind tracking, 135 MHz,
  nearest SFR word and zero timing offset. P1/P2 decode nominal 7 and
  15 MSym/s as 6999999 and 14999998, selecting ACLC/BCLC 2c/1c and
  0c/1b instead of nominal 0c/1b and 2b/1a. No change at 22 or 27.5.
  Compare live recovered rates and vendor selection near thresholds;
  coefficient differences alone do not establish impaired reception.
- [ ] **09: blind** axe-blind-audit.sh: at 10 MSym/s coarse timing votes and AGC2
  averages leak across frequency steps. 3 + 2 votes accept a candidate;
  AGC2 1000 then 11700 yields 11800 at step two, above 0x2e00.
  At 22 MSym/s and 10 MHz range there is only one coarse step; the
  known DVB-S2 cold path does not use this blind algorithm.
- [ ] **09: blind** axe-blind-center.sh: DVB-S blind retries after no coarse lock,
  10 MHz search range. P1/P2 only sample the requested tuner center
  for KREFTMG=110. At 80/50/20 they start at the prior final offset:
  +4 MHz (1 and 5 MSym/s), +3 MHz (10 and 12). Controls 12.001, 22
  and 27.5 MSym/s stay centered. Host-only --candidate recenters on
  retry. Verify actual weak-signal acquisition before changing tuning;
  demod capture range and live RF not modeled.
- [ ] **09: blind** axe-blind-edges.sh: valid DVB-S IF at 950/951/2149/2150 MHz,
  5 MSym/s, no coarse candidate. On P1/P2 two of five steps exceed
  tuner range. nim_set rejects them and clears cached IF, but search
  samples the previous tuning. Upper-edge passes end with IF unknown.
  954/975/2146 MHz and all 22/27.5 MSym/s controls pass. Host model
  with successful tuner I/O. Skip out-of-range steps before tuning;
  no real missed transponder demonstrated.
- [ ] **RF: vendor comparison** axe-blind-candidate.sh: DVB-S explicit tune uses blind acquisition.
  At a +3 MHz tuner step, requested 1 MSym/s and measured 2 pass both
  fine and range gates; reverse fails fine on P1 and P2. At zero offset
  22 and 27.5 pass both ways. Host model assumes candidate acquisition;
  verify the actual TSID with adjacent carriers before changing tolerances.
  Distinguish intentional blind discovery from a targeted channel tune.
- [ ] **09: FEC/carrier** FEC polling caches HEADER_MODE once. After a successful demod lock,
  a transient SEARCH at FEC entry masks recovery 10..90 ms later on P1/P2
  in a simulated 100 ms window. Optional --candidate resets per-step
  accumulators and rereads mode each poll in a host-only copy.

- [x] RC10 axe-fifo-budget.sh (frontend src): P1/P2 cut 3 TSFIFO_LINEOK
  uses elapsed monotonic time including I2C instead of counting msleep(1)
  calls. No sleep on immediate lock. Simulated 22/5/1 MSym/s budgets
  100/550/1700 ms include a final poll. Check weak signals on hardware.
- [ ] **open: timing** axe-cold-budget.sh: Cut 3 DVB-S2 cold search after the power
  check passes but HEADER_MODE remains SEARCH. On P1/P2 the demod polls
  alone request 28500 ms at 1 MSym/s, 23810 at 2, 9500 at 2.001 and
  6500 at 5. Immediate lock requests zero poll sleeps. sec_search holds
  global sec_lock across search_orig; measure concurrent peer status
  and tune latency on the other chip. Not measured wall time or proof
  of TS interruption. Preserve serialization for shared SEC and power.
- [ ] **open: timing** axe-cold-budget.sh also compares cold retry CFRINIT with initial
  CFRLOW/UP on cut 3. At 8 MSym/s P1/P2 write +/-5998.5 kHz outside
  +/-5598.9 kHz for the last two of six retries. At 8.004 MSym/s only
  four retries, all inside. No-lock polling requests 3530 vs 2470 ms.
  Check whether DMDISTATE 05 applies these limits before changing the
  sweep. Register writes alone do not prove wasted retries or missed RF.
- [ ] **open: timing** axe-search-audit.sh: full S2 fallback sweeps (no lock, signal
  present) end on an unmatched negative step at 20895/35001 rates per
  path, even with --candidate. At 27.5 MSym/s RC5 writes -2936..+2128
  CFR counts; correcting the high byte gives -3192..+2128. The extra
  negative center is beyond the nominal +/-5.5 MHz window. Compare
  acquisition near both edges before adding or removing a step. No
  missing in-window center demonstrated; 22 MSym/s has complete pairs.
- [ ] **09: FEC/carrier** DVB-S2 cold fallback after missed lock with timing present (>=10M):
  axe-search-audit.sh sweeps 10..45 MSym/s in 1 kSym/s steps on both paths.
  CFRINIT1 uses truncating signed division by 256, not the high byte.
  At 22M the first negative step is -592 instead of -848 (+527.34 kHz
  at 135 MHz). Trace whether fallback was entered before attributing
  any startup errors; it is not periodic tracking. Optional --candidate
  tests unsigned shift in a temporary host copy only.
- [ ] **RF: vendor comparison** axe-demod-audit.py: after missed S2 cold lock, check_timing_lock
  sets RTCS2 to 40 then 68 hex, not the initial 44. Both paths, 10/22/
  27.5/45 MSym/s, 2 and 3 timing votes. Next cold start restores 44.
  At 3 votes software fallback proceeds with 68; no explicit RTCS2
  rewrite in normal S2 tracking. Vendor P1 trace confirms 44 for 22M
  setup only. Check actual fallback use before changing loop settings.

- [ ] **09: FEC/carrier** Carrier conversion: axe-carrier-audit.sh sweeps all signed 24-bit
  samples at 135 MHz on P1 and P2. Arithmetic shift plus signed remainder
  biases negative offsets (raw -1: -32968 vs -8 Hz). Per path 4095 false
  rejects at the 5500 kHz gate for non-blind >=10 MSym/s. The host-only
  magnitude-shift candidate matches signed division. Tracking writes raw
  CFR2/1 to CFRINIT, not this conversion. Not evidence of live CC loss.
- [ ] **RF: vendor comparison** Compare cold S2 22M before/after tracking. Vendor P1 trace ends
  search setup with CARFREQ=4b, RST_HWARE released before start; no
  visible AGC2REF write. RC5 programs AGC2REF=38, CARFREQ=4b at start
  and 49 in tracking, pulses TS reset after tracking, then checks FIFO
  after demod/FEC lock. Capture final vendor state before concluding
  that any post-lock writes differ.

- [ ] **RF: vendor comparison** SCR/JESS partial load: axe-clock-audit.sh models rx_power from
  clear STOPCLK bits. A/B/AB/C/D/CD leave one chip with both paths
  parked (6a/1e). Vendor _demod900_standby_on (.text ed80..ee1a)
  additionally stops shared FEC and TS clocks (7a/1f) and sets SYNTCTRL
  standby when both paths are parked. RC5 idle_enter requires board
  idle. Compare watts and retune reliability with the SEC master on
  either chip. Do not assume the unused demod can sleep while sending
  commands or supplying clocks. No physical power delta measured.
- [x] **baseline** SCR/JESS rx_power: 4 paths x 65,536 initial STOPCLK1/2 pairs.
  Repeated park/wake preserves shared FEC/TS bits, sibling Viterbi changes
  and the other chip. Mock successful I2C; no whole-chip sleep or timing.
- [ ] **defer: injected failures** axe-idle-faults.sh: inject one transient I2C failure per modeled
  operation. Standby entry recovered 62/64 times; two gate faults latched.
  On wake, 66/66 retries failed without bus access. SCR/JESS path park
  or wake failures blocked the next search on both the sibling and the
  other chip (72/72 each), despite simulated good peer status and intact
  sibling clock/ADC bits and remote register bank. Local registers changed
  in 56/72 cases (includes failed verification after writes). Distinguish
  uncertain gate state from recoverable path errors before retrying.
  Host model only; no evidence of a live CC gap from this mechanism.
- [ ] **RF: vendor comparison** Compare effective decoder state on both chips after wake and lock.
  Vendor trace shows GENCFG=1d and TSTRES0=80/00 on both, matching init.
  Visible GAINLLR NF4..9 and NF17 match the cut >=20 overrides. NF10/11
  are truncated; NF12..16 and iteration limits are not established.
  For normal-frame 8PSK 2/3 compare FA0C/FA4C (RC5 init 37/20 hex).
  PDELCTRL2 is 01/21 on P1/P2; both set NOBCHERRFLG_USE. Bit 5 is
  unnamed in this header. Do not equate UP/BBF with LDPC/BCH counters.

- [ ] **RF: vendor comparison** Check DVB-S2 short-frame support against vendor and silicon limits.
  axe-modcod-mask.sh: cut 0x30 activation writes stay on the selected
  path. P1/P2 dual masks allow 34/34 normal and 0/34 short QPSK/8PSK
  combinations including pilots on/off. Single-mode control allows both;
  AXE configures dual even for one stream. Register model only, not an
  RF test or evidence of a vendor regression. Preserve peer operation.
- [ ] **defer: injected failures** Long-frame tracking selector in axe-tracking-audit.sh: P1/P2 read
  DMDMODCOD twice. Simulated zero on first read (8PSK 2/3, 22M) writes
  Q=3a (pilots on) or 3b (off) and skips ACLC2S28. Zero on second
  selects 39 even with pilots
  on (expected 29). Check one coherent, error-checked sample before
  programming. No observed bus failure or pilot state for the live gap.
- [x] **baseline** Optional fourth argument: pinned vendor ELF for axe-tracking-audit.sh.
  Cut 0x30 long-frame carrier loop: 132/140 matches (14 rows, five rate
  buckets, pilots on/off). Only 8PSK 3/4, 5/6, 8/9 and 9/10 differ above
  25 MSym/s. At 22M 8PSK 2/3 both columns agree (29/39 hex). This compares
  table values, not the live frame type, pilot selection or write timing.
- [ ] **RF: vendor comparison** Compare GAUSSR0/CCIR0 after cold S2 and S -> S2 without standby.
  Vendor _demod900_stop_search .text fb50..fb68 has a cut >= 0x30
  double write ac 2c at f4c0 minus path offset. Not observed in the old
  I2C log. stv0900_track_optimization writes 98/18 or 18/18 for DVB-S
  but not this pair for S2. Verify retention at f4c0/f4c1 and f2c0/f2c1
  before considering changes; check both paths and existing peer lock.

- [ ] **09: readback/stats** axe-retune-audit.sh: real stv0900_algo and get_frontend with mocked
  acquisition and parameter extraction. After a successful tune, 8/16
  simulated failures keep result.locked set on cut 0x30 (P1/P2, cold
  and blind). No carrier returns prior parameters; out-of-range returns
  rejected parameters. No AGC and failed FEC clear both. Check invalidation
  before search and FE_GET_PROPERTY after failure. This does not imply
  FE_READ_STATUS reports lock or that the AXE delivery gate opens.
- [ ] **open: native DVB** Inversion: stv0900_search always requests IQ_AUTO. get_frontend
  does not export detected spectrum. P2 tuner swap is set at init and
  cleared by sec_prepare on B/D; distinguish wiring from spectrum control.
  Compare forced ON/OFF vs AUTO and detected spectrum across paths.
- [ ] **09: readback/stats** Native channel scan: sh debug/axe-modulation-readback.sh with
  patched frontend source directory (RC5 exits 1). Given a DVB-S2
  8PSK 2/3 lock on P1/P2, DTV_MODULATION returns the cached request
  (AUTO, QPSK or 8PSK) rather than the detected modulation. Real MODCOD
  mapping, getter and property branch; lock assumed, no RF acquisition.
  Check whether scanners persist the result before prioritizing a fix.

- [x] **baseline** STV0900 MIS selector: 256 IDs on each path followed by
  NO_STREAM_ID_FILTER clear FILTER_EN without changing the peer in the
  register model. No live multistream reception tested.
- [ ] **defer: generic minisatip** axe-isi-audit.sh also exercises set_adapter_parameters with stubbed
  PID handling and identity source mapping. Six successive 1 MHz steps
  move cached 11493 to 11499 MHz without do_tune for master or secondary;
  the original request then compares unequal. A direct 6 MHz step does
  not match. QPSK DVB-S to DVB-S2 alone changes cached system without
  tuning. Compare against last successful tune, not last client request.
  Check real PLAY and adapter selection separately.
- [ ] **defer: generic minisatip** minisatip adapter reuse: axe-isi-audit.sh runs the actual comparison
  and merge functions with host stubs. ISI 7 -> 0 requests a retune, but
  PLS 123 -> 124 alone does not. A frequency change with omitted ISI/PLS
  retains 7/123. Check end-to-end reuse vs fresh adapter; preserve both
  fields for PID-only requests. The script now requires a C++17 compiler.
- [ ] **open: fixed PLROOT** AXE sec_prepare writes fixed PLROOT bytes by adapter. The DVB core
  caches DTV_SCRAMBLING_SEQUENCE_INDEX but the driver does not apply it.
  Do not advertise arbitrary PLS support based on FE_CAN_MULTISTREAM.

- [ ] **09: readback/stats** Handle I2C errors in SNR sampling. With lock readable and synthetic
  noise 0x1000, failing all 32 noise byte reads reports success and
  maximum SNR on both paths and standards. No live I2C faults established.
  Locked legacy status + strength + SNR + BER use 57 (S2) or 58 (S)
  transfers with debug off. The frontend semaphore is per FE; sec_lock
  serializes search/status/sleep but not legacy stats on a sibling.
  Check existing polling alongside peer tunes before adding more locks.
- [ ] **09: readback/stats** Legacy BER: axe-stats-audit.sh reproduces a u32 multiply wrap on
  both paths and standards (constant synthetic 23-bit count 439787 ->
  439788 gives 524287 -> 0). Check reachable counts and use a wide
  intermediate. This affects reporting, not proven TS loss.
- [ ] **09: readback/stats** Locked status 0x1e lacks FE_HAS_SIGNAL. Check consumers and DVBv5
  stats availability. Legacy SNR + BER request 21 + 25 ms of sleeps
  per locked query before I2C overhead. Compare polling on/off during
  the status test below. Simulated UP=29 gives 29 UC blocks on S2;
  DVB-S returns zero without reading that counter, not a clean bill of health.

- [x] **baseline** Host ring/status audit: 150,528 position/delta pairs at 21,504
  packets including u32 wrap, unstable snapshots and overflow rejection.
  Observed loss closes the boundary; a matching relock requires an empty
  snapshot to reopen. A loss and recovery between worker observations
  leaves it open if the tune epoch is unchanged. No DMA timing modeled.
- [ ] **RF: live trace** Compare the same uninterrupted tune with and without optional
  FE_READ_STATUS polling. sec_status changes stream_locks even on a client
  query. A single unlocked result can suppress delivery until another
  successful status or search. The Linux custom algorithm uses 60 * HZ
  after a lock transition; a client ioctl does not update that timer.
  Trace existing calls, discarded deltas, BBF/UP and CC; avoid introducing
  extra status reads in the control run. Do not equate loss with retune.
- [ ] **open: policy** Check XP70 push_failures explicitly alongside the LIVE return code.
  The shutdown summary logs 0x44dc but does not directly fail on it.

- [x] **baseline** Batch model: 74,496 combinations of adapters, 1..96 packets, ring
  wrap positions, filter transitions and capacity. No byte/order mismatch
  for accepted TS packets. Uses real quad_batch/quad_runs and a reference
  PID sink, not the actual section assembler, DMA or scheduler.
- [ ] **open: policy** Decide TEI policy. quad_batch drops TEI and reserved AFC before both
  paths; Linux dvb_demux_feed_err_pkts defaults to 1. The fast path also
  bypasses optional DVB core TS counter diagnostics. Do not equate aggregate
  bad_ts with a measured RF error count.
- [x] **baseline** DVR cut model: aligned 752 bytes flushed; read-busy/control-busy
  retain 752, partial retains 751. Busy logs say bytes=0 without measuring.
- [ ] **open: queue boundaries** On one retune with retained filters, capture old/new PAT TSIDs on
  DVR and section descriptors separately. Check for queued old data after
  a busy cut; the DMA boundary does not clear per-filter section queues.
- [ ] **10: DVR** axe-dvr-overflow.sh: simulated retune while blocking axe_dvr_read
  waits after copying 188 bytes. Empty ring, read-busy cut, one new
  packet with same PID: one 376-byte return spanning both tunes, error=0.
  Nonblocking control returns two 188-byte reads with cut between calls.
  minisatip dvb.cpp opens DVR nonblocking. Check native clients retaining
  a blocking descriptor across tunes; flushing cannot retract copied bytes.
  Deterministic wait hook only, not a live concurrency or CC test.
  Avoid waiting under delivery_lock for a blocking reader.

FE1 ARD HD, SCR UB5, 1175 MHz, Fuba DEK 584. The replacement receiver
had a video CC gap with UP=29 in run 7 of the fixed-filter RAM test
(ynQ4Mk, stopped early). Release 27 with the persistent original profile
passed 40 HTTP captures (3f16i39y). Not a controlled driver-only comparison:
the RAM test restarted minisatip and verified standby on every iteration;
the HTTP test left it running and waited 45 s. Neither a new tune per HTTP
request nor zero demodulator errors on the original stack is established.

- [ ] **RF: live trace** Identify the actual original module and minisatip, including profile
  overrides. Compare configured and applied baseband gain. Record FE1 tuner
  banks during ARD reception and after idle, separately from timed captures.
- [x] **baseline** Stock RC5 on replacement .13, FE1 UB5: same HTTP-only procedure
  (m6419epq), 40/40 PASS, TSID 1019 and zero trailing bytes throughout.
  Both stacks passed without service restarts. No standby verification.
- [x] **baseline** RC5 log tail: epochs 35..40 each show wake, FE1 search success and
  standby. Counts 58 standby / 57 wake / 46 FE1 searches are not scoped
  to the 40 HTTP requests. Do not infer a wake for every request.
- [ ] **RF: live trace** Compare restart and persistent-service runs with scoped logs.
  Separate warm reuse from repeated standby. RAM trials also changed
  instrumentation and tuner programming; restart causality is not established.
- [ ] **RF: vendor comparison** PLL: build and run `cc -std=c11 -Wall -Wextra -Werror debug/axe-pll-audit.c -o /tmp/axe-pll-audit`.
  Reference: axe_fe_157.ko SHA256
  `4e4c11827e1af6aae5672ecbb89b64b72d009c05e49e6c92d52f28e52265868f`.
  SH4 .text 0x11eec compares integer MHz with 1149, 0x1201a indexes
  .rodata+0xb02. At 1175 MHz: RC5 /4, VCO 4700 MHz, CP7; reference
  /2, VCO 2350 MHz, CP0. Verify on live hardware before changing defaults.
  At 1075, 1225 and 1325 MHz CP alone differs. At 975 MHz both match,
  so divider choice alone cannot explain all observed gaps.
- [x] **baseline** Release 27, original profile, axe_fe.ko MD5
  `c59df74ffcec2bf240cf0c2efa1f2535`, gain 0 dB. On FE1 ARD UB5 the two
  live dumps 25 s apart match: tuner 0x60 registers 0x0a..0x12 =
  `0e 30 9c 54 55 05 0f 44 01`. This confirms /2 and CP0. The lower
  five filter bits are 15, not 19. These snapshots do not establish the
  acquisition sequence. Do not copy the final calibration status as a command.
- [x] **baseline** FE1 ARD UB5 reference PLL RAM trials: 39.7 MHz 20 clean then
  gap on start 17 of second series (UP=29); 30 MHz gap on first start
  (BBF=1 UP=1). Both stopped on first gap; neither setting prevents it.
- [x] **baseline** Compare STV6120 calibration commands at unchanged IF. In axe_fe_157.ko
  the _satpll6120_correct_lpf callback (.text 0x11c80, write relocation
  0x11d30) sends register 0x10/0x06, divider plus filter, 0x44, 0x02
  (RC only). Static satellite path: _fe_sat_program_freqency 0x4cf6..4d36
  starts at round(SR_kSym * 135 / 100). _fe_process_thread_state
  0x61b0..6224 skips correction on rolloff read failure or 35%; for
  25/20/15% it calls slot 0xe0 with round(SR_kSym * (100 + R) / 100).
  _satpll6120_calculate_lpf 0x11ae0: clamp(floor((width_kHz + 11000)
  / 2000) - 5, 0, 31). At 22 MSym/s this predicts initial code 15,
  then 14/13/13 respectively. Verify actual rolloff and writes on hardware.
  `sh debug/axe-pll-repeat.sh` models both paths at 1175 and 1210 MHz:
  RC5 rewrites all nine bytes including address and requests RC plus VCO
  (0x06) even for a filter-only change (29 to 19 at 22 MSym/s).
  Fixed-bandwidth trials still had gaps; no causal link established.
- [ ] **RF: vendor comparison** Compare initial and post-lock filter writes separately. The saved
  1210 MHz vendor trace shows register 0x10=0x0f at programming, not
  necessarily after acquisition. The fixed RAM trial uses 39.7 MHz
  throughout; stock RC5 can reprogram the full bank on bandwidth changes.
  Isolate the PLL profile in a RAM-only trial, keeping bandwidth constant.
- [ ] **RF: vendor comparison** Compare SCR command bytes, voltage/tone timing, wake order, STV0900
  acquisition and tracking on P1 and P2, then peer continuity on both chips.
  Check low/high symbol rates, DVB-S/S2, direct, Quattro and JESS separately.
  Correlate lock and BBF/UP with DMA, DVR and client CC before attribution.
- [x] **baseline** Host PLL sweep, integer IF 950..2150 MHz: 461/1201 differ from the
  reference model. Divider differs at 1150..1190; pump only at 950..961,
  1062..1098, 1195..1209, 1211..1235, 1306..1349, 1460..1510, 1549..1679,
  1681..1693, 1858..1922 and 2124..2150. This includes direct IFs
  1611 (ZDF), 1597 (3sat), 1880 (SPORT1), 1588 (RTL), not 1743 (ARD).
  Differences are not failures. Filter and calibration are separate.
- [x] **baseline** Run `sh debug/axe-routing-audit.sh`: production tuner access and sleep
  with simulated registers, 16 x 16 masks per SCR master, Direct and
  Quattro, plus all 256 simultaneous Quattro assignments. This checks
  selectors and enables, not SEC timing, physical RF or demodulator lock.
- [ ] **NIM: routing** Quattro -> off -> Direct with a still-powered STV6120: routing audit
  models the SEC mode flags and pair reset. Register 9 retains the previous
  input in all 12 non-identity cases (12/16 wrong vs 0/16 after last close).
  Both modes cache direct=true, master=0. Reject live mode changes or
  invalidate routing on mode change; retest both chips with a peer open.
  Not a reproduction of the SCR continuity gaps.
- [ ] **NIM: routing** Quattro: axe-routing-audit.sh counts two tuner_route writes on
  first access (second identical) and three unchanged register 9/10
  writes for three modeled same-plane accesses (IF, cold BW, track BW).
  Vendor axe_fe_157.ko _satpll6120_set_input_matrix compares both cached
  bytes (.text 11ba0..11ba4, 11be6..11bf4) and skips I2C if both match.
  No demonstrated RF glitch. Verify peer continuity before optimizing.
- [ ] **RF: vendor comparison** axe-routing-audit.sh: tuner_start writes CTRL20/23 (15/18 hex)
  as 8c on 60 and in Direct on 63, but skips the 15..18 burst on 63
  for shared inputs. Assuming SP4336SVb rev A1 p.5 reset values and
  retention, C/D alone see 4c cold vs 8c after Direct and last close
  for all four masters. A/B see 8c either way. These are reserved test
  registers. Vendor axe_fe_157.ko _satpll6120_init copies .rodata+afc
  (15 8c 00 00 8c) and writes it per chip (.text 1250a..12522, loop
  12552..1255c). Compare live AXE readback before any change.
  Model only, no evidence of reception loss.
- [ ] **RF: vendor comparison** SCR with C, D or CD only: axe-routing-audit.sh starts chip 0x63
  at CTRL10=30 hex (vendor idle dump). RC5 sets LNA A via 0x37 even
  for masters 2..4. Compared with just the vendor matrix operation
  (axe_fe_157.ko .text 11b96..11b9c, OR selected LNA), extra bit 04
  in 9/12 cases, none on master 1. RF selection correct. Check live
  vendor CTRL10 and watts before changing: earlier routing may have
  enabled A already, and the board may require it. Not LNB voltage.
- [ ] **RF: vendor comparison** Compare original FE2 alone on SCR LNB1 (then AB -> B) with RC5:
  reg 9 on 0x60 remains 01 in RC5; B selects RF1 unlike A/C/D on RF0.
  The host test records this exception, not evidence of correct reception.
  Recheck masters 2..4 with a non-master stream; compare against LNB1.
- [ ] **RF: vendor comparison** Quattro: axe-routing-audit.sh compares a single viewer with the
  same viewer after sibling close and a same-plane retune. In 24/64
  combinations register 10 retains an extra RF enable via the closed
  path's rf_pair selector. Active RF selection and enable correct in
  all 64. Compare power A alone on HH vs A HH + B HL -> A HH.
  Not a measured power penalty; preserve fixed connector supplies.
- [ ] **RF: vendor comparison** Last close in Direct and Quattro: axe-routing-audit.sh starts
  with CTRL10=0c/30 and parked CTRL2/11. PATHon clears but Syn/SDoff
  remains 1/0 on a previously used bank for 15/15 masks in each mode
  vs 0/15 per SCR master. tuner_restore only restores CTRL10 and
  idle_enter skips sec_direct. Vendor standby (.text 11d84..11d9c)
  also sets Syn/SDoff to 0/1. Compare watts before first tune and
  after last close in each mode, keeping Quattro feeds fixed. Register
  model only: PATHon may gate the synthesizer independently.
- [ ] **RF: vendor comparison** Direct and Quattro: check A, B, AC, CD -> D, ABC -> BC and idle.
  RC5 sets both RX enables on every used chip (12/15 nonempty masks
  have an extra enable). Vendor standby clears one bit (0x11d8c).
  Measure power and peer CC before changing anything. Keep fixed Quattro
  supplies and tones independent of individual receiver sleep.

### STV0900 comparison (RC5)

Run `python3 debug/axe-demod-audit.py out/rc120/out/linux-6.12.122-axe/drivers/media/dvb-frontends ../../axe_debug/axe-fe-vendor-i2c.log`
from this checkout with a patched build tree. The older trace covers init
and FE1 ARD 1210 MHz with gain 16 dB, not the Release 27 UB5/0 dB test.
Seven demod transfers are truncated. Reads show no trustworthy return data.

- [x] **baseline** 333 named REGx/FLDx pairs agree with the P1/P2 offset. Host execution
  of stv0900_start_search (cut 0x30, 135 MHz, cold DVB-S2) at 1, 5, 10,
  22, 27.5 and 30 MSym/s writes only the intended path. At 22 MSym/s
  P1 matches all 17 overlapping final writes/masks. RTC, EQUALCFG,
  FFECFG and TCTL4 are unseen during vendor tune. Not a timing comparison.
- [x] **baseline** axe-rate-audit.sh: 88,002 P1/P2 cases at 135 MHz (1..45 MSym/s,
  step 1 kSym/s). INIT/UP/LOW monotone, ordered, within one count of
  exact floor. Direct S2 -> S -> S2 selector writes restore enables,
  CAR2CFG and preserve other STOP_CLKVIT bits; nested helpers stubbed.
- [ ] **RF: vendor comparison** Compare the earlier SFR setup separately from start_search. At 22M
  INIT/UP/LOW are 29b8/2bce/27a2 vs vendor 29b7/2bcc/27a1 at f45e.
  At 135 MHz one count is about 2060 sym/s. Not evidence of CC loss.
  Model with configured 35% rolloff and nominal SR: cold/track filter
  codes 29/19 at 22M, 31/23 at 27.5M. First code 31 on this grid at
  23.210/38.519 MSym/s. Log actual measured SR, rolloff and programmed
  filter after lock on the same tune; do not infer analog cutoff from code.
- [ ] **RF: vendor comparison** Isolate PN4 first. 06-dvb.patch mentions CAR2CFG but writes TCTL4
  0xff48 bit 0x20 on A/C only at 22 MSym/s. stv0900_sw already writes
  CAR2CFG=66 on cut 0x30 (vendor line 177). No explicit PN4 clear found.
  Log before/after 22 -> 27.5 -> 22 without standby, then with standby.
  Compare a RAM build omitting only that write; do not infer reset value.
- [ ] **RF: vendor comparison** Check B/D against vendor P2. CFRUP=0x12f6 on A/C vs 0x0a9e on
  B/D at 22 MSym/s; early TS reset release also differs. sec_prepare
  writes PLROOT 04 00 00 on A vs 00 00 01 on B/C/D and vendor A.
  Different encodings need not select different sequences. Record IQ,
  STOPCLK, lock, BBF/UP, PAT and CC with the same IF and active sibling.
- [ ] **RF: vendor comparison** Init table overlap 85/183 per chip, 29 differences each BEFORE
  overrides. TSCFGH becomes d0 in board config, F22TX/RX become bf at
  135 MHz; vendor also changes MODCOD during acquisition. Compare effective
  values after wake, search and tracking, not just initialization constants.
- [ ] **RF: vendor comparison** axe-rolloff-audit.sh: tracking uses the shared 35% init value,
  not the per-path ROLLOFF_STATUS read before track optimization. At
  22 MSym/s on P1/P2, simulated 20/25% still programs filter code 19
  vs 18 using the reported value. Cut 3.0 clears MANUALS2_ROLLOFF
  only after final lock. Check when status is reliable and whether the
  extra margin is intentional before considering a per-path change.
- [ ] **RF: vendor comparison** Retune without sleep: stv0900_set_tuner calls frequency before
  bandwidth. nim_set uses the previous tracking width for the new IF.
  axe-pll-repeat.sh models 27.5 -> 22 MSym/s on P1/P2: 1588 -> 1743 MHz
  writes filter 23 then 29 before tracking, both with calibration 06.
  With unchanged 1175 MHz and valid PLL status only 29 is written.
  Compare acquisition time and peer continuity on direct retunes before
  considering combined programming. Not an explanation for idle SCR gaps.
- [ ] **RF: vendor comparison** axe-pll-repeat.sh: on P1 and P2, model DVB-S2 cold acquisition at
  1175 MHz, 35% rolloff and exact recovered SR. At 40 MSym/s the 96 and
  64 MHz callbacks write identical STV6120 banks including calibration
  command 06 (filter capped at 31). At 22 MSym/s the banks differ.
  Check tracking lock and TS continuity before changing reuse rules;
  host bus simulation proves repeated commands only.
- [ ] **RF: vendor comparison** Trace post-lock bandwidth callback and PLL calibration. Core tuner
  setters return void and only debug-log negative callback results. Inject
  a failed tuner write on a test bus and check stale lock cannot pass.
  Still need vendor DVB-S, low-rate, Direct/Quattro and peer retune traces.

- [x] **baseline** Host fault reproduction: `sh debug/axe-demod-faults.sh out/rc120/out/linux-6.12.122-axe/drivers/media/dvb-frontends`.
  Exit 1 expected on RC5. A failed or short read followed by a successful
  field write changes STOPCLK2 14->02 instead of 16 on P1 and 0a->04
  instead of 0e on P2. Failed writes also leave errs=0. Simulated bus only.
- [ ] **defer: injected failures** Prevent writes after failed reads, propagate short transfers and
  errors per operation without poisoning the other path or future tunes.
  With tuner_access=-EIO and forced demod success, actual nim_set and
  sec_search admit all four paths in each mode despite error[p]=-EIO.
  A failing search blocks the affected path; retry with working tuner passes.
  This tests stream_locks, not actual stale lock, PAT or client delivery.
- [ ] **RF: vendor comparison** Compare OUTCFG with both paths active: dual_ts=4a vs vendor A-only
  6a (OUTSERRS2_HZ). Do not copy a single-stream output mask to a dual setup.

### Shared SCR/JESS supply and stream migration

- [ ] RC10 axe-custom-retry.sh: during shared 18 V the CUSTOM worker
  defers acquisition, mutes only the searching path and retries after
  return to 13 V. Host tests cover stale lock on P1 and P2. On hardware
  compare voltage duration and peer TS with and without a peer searching
  an empty channel. Separate userspace ioctls are still not atomic.
- [ ] **partial: unchanged command reuse** axe-ub-audit.sh: sample sec_status with forced FE_HAS_LOCK after
  successful SCR/JESS send, before new search (4 masters x 4 targets x
  2 protocols per case). Changed command reports lock but stream_locks
  stays muted 32/32 with or without prior burst failure. Identical command
  reuses searched; after -EIO and retry, eligible 32/32 with peers (13 V),
  0/32 alone (OFF cleared searched). Without failure eligible 32/32 either
  way. Trace actual polling order and carrier before changing relock policy;
  no PAT, DMA or physical RF modeled.
- [x] RC10 axe-ub-audit.sh: unassigned slot, truncated frame and direct
  switch on SCR/JESS master request 13 V with peers and count the error
  (24/24 simulated cases). No burst and peer masks unchanged.
- [ ] **SEC: FIFO** Run `sh debug/axe-sec-fifo.sh out/linux/drivers/media/dvb-frontends`
  (RC5 exits 1). sec_burst logs but ignores TX status before writing.
  Four ports x mini/committed/SCR/JESS: 16/16 writes each with pending
  bytes (11 hex) or full FIFO (48 hex); all report success if the mock
  acknowledges and returns 30 hex afterwards. Persistent full times out
  after writing. Check bounded readiness before submitting a new frame,
  especially after timeout. No evidence of actual overlapping commands.
- [ ] **SEC: FIFO** Same FIFO audit, I2CCFG restore: one failed write recovered on
  4/4 ports. If both writes fail without effect, the mock retains 9
  instead of 8. Subsequent sec_burst calls reject cfg-before even after
  bus recovery: Direct same/sibling 4/4 each, other chip 0/4; shared
  master SCR and JESS 16/16 each (four masters x four logical adapters).
  Check bounded, verified recovery under bus lock without resending the
  original frame. No external reset, supply handling or live TS modeled.
- [ ] **SEC: UB** axe-ub-audit.sh: patched minisatip send_jess encodes input IF in
  MHz minus 100 in 11 bits. 2147 encodes 2047, but 2148/2149/2150 wrap
  to 0/1/2. Reject unrepresentable IF before sending; verify reachable
  LNB configurations separately. Do not confuse IF with user-band center.
- [ ] **SEC: UB** AXE sec_send treats T=0 as a tune. Model based on OpenPLi Enigma2
  lib/dvb/sec.cpp prepareTurnOffSatCR; PIN variants synthetic. On success
  commanded stays set while target lock clears (2688/2688, peers intact).
  Check subsequent search and power decisions without minisatip's park
  hook. Not evidence of physical LNB state. JESS PIN 1/255 accepted;
  SCR PIN 0x5c rejected by driver and deliberately excluded by launcher.
  In a direct call bypassing launcher, minisatip returns the user-band
  frequency even on rejection. No hardware commands issued.

- [x] **baseline** Run `sh debug/axe-scr-close-audit.sh out/rc2/out/pkg/minisatip.AiCQL8/minisatip/src`
  with a patched minisatip source tree. Normal DVB voltage-off then sleep:
  all 256 nonempty mask/close orders across four masters preserve remaining
  locks and shared voltage on a successful mock supply. The last close
  powers down. No timing, real voltage or concurrent callbacks simulated.
- [ ] **SEC: close** SCR/JESS native DVB: axe-scr-close-audit.sh keeps the tuned master
  writer open and opens one untuned peer writer. Explicit master voltage
  OFF before peer close returns success but leaves 13 V requested and
  the master stream_locks bit set after peer close (12/12); OFF after
  peer close: 0/12. Last close powers down. sec_voltage protects all
  opened peers, not just active ones. Check real voltage and TS; preserve
  peers during acquisition and distinguish explicit OFF from core close.
- [ ] **SEC: close** Same host audit, shared SCR/JESS supply at 13 V: master closes
  with each nonempty peer subset (4 x 7). OFF requested and peer masks
  lost in 0/28 normal cases, 28/28 with idle_pm=0 and 28/28 on a failed
  redundant 13 V write with idle_pm=1. Separate supply lifetime from
  parking, including last-peer cleanup. Avoid redundant writes when
  known at 13 V; retain safe shutdown for uncertain voltage. Verify
  peer TS on hardware. Not a single-FE CC explanation.
- [ ] **SEC: close** Same audit, non-master closes while master stays active: with
  idle_pm=0, idle_closed clears opened but leaves the closed path in
  stream_locks and retains current_cmd (48/48 vs 0/48 with idle_pm=1).
  Remaining paths and 13 V preserved in both modes. Clear per-path SEC
  state independently of parking. Check reopen with the same command
  and a DVR feed still open; actual stale TS delivery not established.
- [ ] **defer: generic minisatip** RTSP SETUP after PLAY forcing A -> B while another slave remains
  in use: close_adapter_for_stream(..., 0) skips park even with zero SIDs
  (8/8 SCR/JESS master combinations). A slave can keep the master descriptor
  open past timeout. Check /proc/axe_tune active, /proc/axe_sec commanded,
  peer CC and watts after 45 s. Compare TEARDOWN, same-adapter retune and
  two clients sharing one mux. Do not park an immediately reused path
  blindly. HTTP captures with independent sessions do not test migration.
- [ ] **partial: first restore error** In sec_off_locked preserve the first idle_leave/rx_power failure:
  the SCR sec_power(OFF) assignment can overwrite it with success. Exercise
  restore failure followed by successful supply shutdown, check idle_fault
  and error propagation before restarting the service.

### Native DVB clients (including VDR, not yet validated)

- [ ] **defer: generic minisatip** axe-pids-all.sh: minisatip update_pids with simulated LIVE wildcard
  rejection and 64 slots, real sorting, no PMT discovery or adapter reopen.
  An initial PID 8192 rejection lowers max_pids to 16. After removing
  the request, 17/24 ordinary PIDs install with rc=0 (fresh: 24/24).
  Fresh 65-PID batch also returns 0 with 64 installed. With -k emulation
  20 wildcard add/delete cycles leave active_pids=20 despite zero slots
  (ordinary PID control: zero). Check shared adapter and RTSP behavior;
  distinguish unsupported wildcard from capacity and report partial setup.
- [ ] **defer: generic minisatip** Same host test, two clients sharing video: sync_pids/update_pids
  remove client 0 audio 5102 before simulated failure adding 5104.
  With the failed request still pending, client 1 keeps existing audio
  and video but adding 5105 fails behind 5104. Clearing the fault and
  retrying only client 1 installs both. Shared old audio remains for
  client 1. Check rollback and request isolation with real PLAY updates;
  no socket cleanup, PMT callbacks or live TS in this test.

- [ ] **10: filters** axe-pid-lifecycle.sh: Linux TSDEMUX_TAP on one fd, actual add/remove
  with simulated successful feed start/stop. Before START or after STOP,
  REMOVE_PID returns success but skips entries with NULL ts; next START
  activates the unwanted PID. While running, one remove drops both
  duplicate entries. Other PID retained throughout. Check native clients;
  minisatip uses immediate start. No duplicate packet delivery inferred.

- [ ] **08: recovery** RC6 priority: unstable reacquisition during an ongoing recording.
  axe-custom-retry.sh: locked -> worker sees loss -> retry succeeds
  but immediate status is zero. P1/P2 x SCR/Direct/Quattro: 0/5 further
  searches at 100 ms status intervals vs 5/5 at 500 ms after failed
  retry. Simulated autonomous lock restores delivery in both cases.
  Verify with intermittent RF loss; consider bounded retry if lock stays
  absent. Preserve peers and avoid redundant retunes on fast recovery.
  Not evidence of packet loss with continuous lock.
- [ ] **08: recovery** axe-custom-retry.sh: after CUSTOM observes lock loss, a successful
  FE_READ_STATUS before the 100 ms retry restores stream_locks but leaves
  SEARCH_AGAIN pending. One extra search on P1/P2 in SCR, Direct and
  Quattro. Direct/Quattro also call axe_dvr_cut once more (request only;
  no buffer or DMA modeled). Client-only loss/recovery before the worker
  samples status triggers neither. Trace relock, epoch and actual flush
  bytes before changing retries; never skip an explicit new tune.

- [ ] **08: recovery** axe-custom-retry.sh: commanded SCR path, simulated failed search
  followed by hardware status 1e. Real sec_search/sec_status keep the
  peer enabled and this path muted, but CUSTOM sees lock, waits 60 s
  and copies 0/0 or previous frequency/SR into the retry request on P1/P2.
  Without hardware lock: 500 ms, requested parameters preserved. Check
  whether a late or stale carrier occurs in hardware. Consider masking
  lock until successful search, preserving relock after prior success.
  No TS or event queue simulation; zero SR would fail search validation.

- [ ] **RF: vendor comparison** Lock event updates the live property cache via stv0900_get_frontend.
  CUSTOM retry after observed lock loss sees measured SR, not nominal.
  Separate host probes: nearest SFR=29b7f0d4 for 22M at 135 MHz decodes
  to 21999998 before timing correction. At 21999998/21999999/22000001
  P1 cold start uses CFRUP=0a9e instead of exact-22M AXE setup (12f6);
  P2 remains 0a9e. Trace final corrected SR and automatic reacquisition
  before changing policy. Not evidence of the original loss of lock.

- [ ] **partial: zero status only** axe-custom-retry.sh runs the kernel CUSTOM branch with mock ops.
  FAILED and unchanged zero status rearm search after 500 ms even in
  ONESHOT. SUCCESS followed immediately by zero status after a retune
  does not rearm search: cached status was reset to zero, delay retained
  (3 s initially, 60 s after lock). A later observed lock-to-zero change
  does rearm after 100 ms. Check client polling and explicit retune.
  A fresh writer without a tune can reach search after 3 + 0.5 s;
  distinguish callback from RF activity (sec_search checks commanded).
  Close does not interrupt an in-flight cold poll loop. No wall-clock
  or hardware measurements; shared Linux DVB core, not vendor evidence.

- [ ] **SEC: repeat** axe-sec-repeat.sh: after simulated lock on all inputs, repeating
  13 V or tone OFF without a new tune clears commanded/searched and
  stream_locks on the addressed FE in Direct and Quattro (16/16 cases).
  Three positive hardware status samples do not restore delivery. Peers
  stay enabled; actual changes to 18 V or tone ON correctly mute. Check
  FE_SET_* and DTV_* on hardware before treating identical commands as
  no-ops: preserve muting for switch changes, recovery and failed commands.
  Linux dvb_frontend.c resets cached status on SEC ioctls; its custom
  algorithm does not schedule another search merely for unchanged zero
  status after successful acquisition. Not a test of SCR/JESS or minisatip.
- [ ] **open: policy** SCR/JESS repeated tone OFF on the shared master: minisatip uses
  master->fe but tests !ad->tune_time per logical adapter. With DISTXCTL
  already 02, axe-demod-faults.sh clean bus records 02 42 02 on P1 and
  P2 (six transfers, DISEQC_RESET pulse). Vendor _demod900_set_distxctl
  skips equal cached values (.text e2b0..e2b4). Verify actual command
  timing on additional FE starts before considering a no-op; preserve
  reset on init and recovery. No demonstrated RF glitch or CC impact.
- [ ] **defer: injected failures** axe-demod-faults.sh: actual stv0900_set_tone, P1/P2 x ON/OFF
  x one failed transfer among six. All 24 report success; simulated
  DISTX_MODE ends wrong in 8 and DISEQC_RESET stays asserted in 4.
  Clean controls pass. Propagate bus failures to Direct and Quattro,
  including sec_off_locked which ignores tone OFF results. Check actual
  22 kHz output separately. No evidence of bus faults on the boxes.
- [ ] **SEC: repeat** axe-sec-repeat.sh, invalid DVB enums (13 and 22000 instead of
  SEC_VOLTAGE_13 and SEC_TONE_ON), starting on vertical high: Quattro
  accepts both, mutes and selects horizontal high or vertical low on
  next search (4/4 each). Direct with mocked -EINVAL callbacks mutes
  both times and requests OFF for invalid voltage. Validate before
  changing AXE state or calling hardware. No valid-client failure shown.
- [ ] **launcher** Shared SCR/JESS input: reject duplicate user-band centers as well
  as duplicate slots. RC5 launcher check accepts both -u and -j with
  0:0-975,1:1-975,2:2-1075,3:3-1125. Also reproduced with JESS PINs
  on the first two entries. Compare MHz after stripping optional PINs;
  retain valid distinct centers. Config error, not a measured CC gap.
- [ ] **launcher** Preserve ordered DiSEqC timings in axe-unicable / axe-satip.
  Host launcher check: -q *:30-108-30-30-30-500 -q 2:30-108-30-30-30-15
  forwards only the latter. A/B/D fall back to minisatip after_tone=0
  instead of 500 ms. Compare with the working single argument
  -q *:30-108-30-30-30-500,2:30-108-30-30-30-15 (wildcard first).
  Check both forms produce identical timings on all four adapters.
- [ ] **open: timing** Quattro switch latency: axe-ub-audit.sh runs send_diseqc for
  position 1, one committed command, no uncommitted command. AXE
  dispatches zero physical bursts vs two in Direct, yet both request
  728 ms of sleeps with launcher default -q *:30-108-30-30-30-500
  (243 ms ending in 15). Includes before_cmd for zero repeats.
  Compare first tune and plane changes with Quattro-specific timing,
  preserving virtual voltage/tone selection. Excludes same-plane skips;
  not measured time to first PAT. Keep Direct and SCR/JESS separate.
- [ ] **SEC: UB** axe-ub-audit.sh: Quattro direct_send mutes the target before
  returning success without a burst, even for committed port 2,
  uncommitted port 2 and mini B (12/12 across four FEs). Peer masks
  unchanged. Direct calls the mock burst in all 12. Reject unsupported
  positions before muting; keep default-position compatibility. Native
  callbacks only, not SAT>IP source dispatch or measured TS loss.
- [ ] **SEC: repeat** Quattro reopen (axe-sec-repeat.sh): voltage OFF, idle_closed,
  sec_init with mock TS reset, then 13/18 V and search without tone.
  requested_high inherits the last session (high after high 8/8,
  high after low 0/8, explicit tone OFF after high 0/8). Decide reopen
  semantics for native clients. Do not reset physical fixed tones or
  clear virtual band on every voltage change within a session.
- [ ] **SEC: repeat** Direct, same open FE (axe-sec-repeat.sh): tone ON, voltage OFF,
  restore 13/18 V. high_band clears without a demod tone OFF callback;
  reported high differs from last successful tone command 8/8, vs 0/8
  with explicit tone ON again. Check actual 22 kHz after re-enable
  before deciding whether to reset the tone or preserve its state.
- [ ] **partial: mask only** Direct diagnostics (axe-sec-repeat.sh): failed 13 -> 18 V change
  with successful OFF fallback, then successful peer search. In 12/12
  ordered pairs direct_failed retains the target bit while shared rc=0
  and send_errors is unchanged (not a burst). Expose failed mask and
  per-path cause in SEC status; axe-report only retains recent events.
- [ ] **SEC: repeat** Direct SEC recovery (axe-sec-repeat.sh): inject -EIO into tone ON,
  committed switch or mini A. A successful retry of just that command
  still blocks search_orig (0/4 FEs each), whereas setting 13 V again
  without retry allows search_orig (4/4 each). direct_failed is shared
  by command types and cleared by direct_voltage. Track failed steps
  separately or define a full replay contract; do not blindly clear on
  any success. Peer lock masks unchanged. Mocked I/O and acquisition,
  no proof of actual wrong-satellite reception or SCR/JESS impact.
- [ ] **open: native DVB** Capability check: stv0900_ops advertises SYS_DSS, but stv0900_search
  leaves it on AUTO rather than SEARCH_DSS. Check actual support through
  the 188-byte AXE path before claiming DSS. Compare legacy FE_SET_VOLTAGE
  and FE_SET_TONE with property readback: DTV_CLEAR resets the property
  cache, not the physical supply. Do not infer the live band from cache.

- [x] **baseline** Host feed model: two program PID sets share PAT, with EIT continuing
  after both recordings stop. Closing the first set preserves the other
  program and EIT. Last-feed DVR flush is requested only after EIT stops.
- [ ] **open: queue boundaries** axe-dvr-overflow.sh: persistent nonblocking DVR, PID 5101 replaced
  by 5102. With EIT held across the switch then stopped, read returns
  376 bytes (queued 5101 + new 5102); without EIT only 188 (5102).
  quad_runs rejects fresh 5101 in both cases. Host model with real
  live_feed and Linux ring/read code. Decide whether to retain queued
  data for existing readers; never flush an unrelated recording.
- [ ] **open: queue boundaries** Same host test: video stopped with two queued packets, EIT the
  only remaining feed. Stopping EIT flushes 376 or 188 unread bytes
  (next nonblocking read: EAGAIN). Reading one byte beforehand instead
  preserves all 375 remaining bytes. Separate DVR end-of-recording
  policy from section lifetime.
- [ ] **open: queue boundaries** Same test: adding a second EIT filter (PID 0x12) temporarily stops
  the shared feed and flushes the last queued video packet before filter
  allocation if video already stopped and EIT is the only feed. Read:
  EAGAIN vs 188 bytes for a different PID (0x11) or still-active video.
  Host selection/stop path through AXE live_feed only; allocation and
  restart not simulated. Not an explanation for continuous-stream gaps.
- [x] **baseline** axe-dvr-overflow.sh: Linux non-mmap DMX_SET_BUFFER_SIZE on DVR
  retains queued data and pending error at identical size. Growing
  377 to 378 bytes discards both packets; shrinking 378 to 189 also
  clears pending EOVERFLOW. Next nonblocking read returns EAGAIN and
  new packets work. Active TSDEMUX_TAP resize returns EBUSY and keeps
  its packet. Host model, no concurrent read. Set size before starting
  feeds as in minisatip dvb.cpp; not evidence of live CC loss.
- [ ] **10: DVR** axe-dvr-overflow.sh: Linux non-mmap DVR callback and ring code with
  simulated waits. Two TS_TAP writers share overflow; TSDEMUX_TAP remains
  independent. Pending overflow returns -EOVERFLOW then recovers. Overflow
  after a partial blocking read flushes and clears the error but returns
  the partial byte count; next nonblocking read sees -EAGAIN. Check client
  behavior before considering kernel changes. Not evidence of RF loss.
- [ ] **open: native DVB** Test writer death with separate demux owner. dvb_frontend.c permits
  one writer per FE, rejects read-only tune requests and checks writer
  count and release timeout, not outstanding feeds, when exiting. Exercise
  process exit, immediate reopen, peer continuity and loss/relock under RF
  attenuation. Host close ordering cannot establish hardware results.

- [ ] **board mode** Decouple board setup from minisatip startup. Currently MINISATIP=no
  skips SEC and LIVE, and axe-satip stop turns both off. Device nodes alone
  do not mean RF capture is available. Provide an explicit board-only mode
  with coordinated shutdown, no competing frontend owner and no daemon restart.
- [ ] **open: native DVB** Exercise standard DVB ioctls without any client writing /proc/axe_*.
  Run debug/axe-dvb-mixed.c with adapter number 0..3, exclusive DVR and
  an external tuning controller holding the FE open without installing feeds.
  One run checks exclusive DVR access, two shared CRC-filtered PAT sections
  alongside TS_TAP, section close/stop/restart, deliberate DVR overflow
  and recovery after buffer resize. Use a dedicated test adapter only.
  Also verify actual VDR
  PAT/PMT, EIT, channel changes, recording and background scans.
- [ ] **partial: limits documented** Document 64 feeds per adapter and live_feed rejecting wildcard PID
  0x2000. Verify explicit errors rather than silent success with LIVE off.
  Test blocking reads and retunes, partial reads, overflow and filter churn.
- [ ] **open: native DVB** Test one FE per SCR slot with per-FE SEC commands: currently only
  the configured master may issue bursts. Verify open-but-idle clients,
  last-feed removal and resume without the minisatip park hook. Do not
  assume stopping all filters means a client has released its tuning lock.
- [x] **baseline** axe-feed-audit.sh: 80 serialized client handoff schedules on four
  adapters across lock, loss, relock with backlog and empty snapshot.
  PAT references retained, video readmitted, sibling PID unaffected,
  no premature DVR flush. Mock registers; real concurrent clients and
  stream continuity still need a hardware run.
- [x] **NIM: feeds** Host reproduction: `sh debug/axe-feed-audit.sh` (exit 1 on RC5).
  4 x 64 slots, 16 lock masks, shared PID handoff and last-feed flush
  passed. RF start with LIVE off returns success without registering a
  PID. Service stop clears owners even if clients keep filters open.
- [ ] **NIM: feeds** Decide RF vs memory input handling before changing live_feed:
  the only connected frontend is DMX_MEMORY_FE. Preserve offline memory
  filtering, avoid mixing DVR writes and live RF, and reject service
  transitions with outstanding RF feeds or restore their registrations.

### Transport comparison (RC5, open)

- [ ] **defer: injected failures** axe-ring-audit.sh: failed QRead readback returns -EIO after
  cached_batch but before advancing consumed/offset. With unchanged
  producer, feed and lock, a subsequent final drain resubmits the same
  seven packets on 4/4 channels for a lost write or stale read, 0/4
  with normal ACK or feed closed. Avoid replay on error teardown while
  preserving STOP/idle checks. Mock MMIO and batch sink, not proof of
  duplicate client TS or of the observed gaps during sustained service.

- [ ] **defer: injected failures** axe-ring-audit.sh, real drain_channel with mock descriptors:
  full counts N-1 batches only. N and N+1 return -EOVERFLOW without
  updating flow. Add separate overrun and consecutive skip diagnostics.
  1000 stable mismatches yield 1000 skips and no progress, final drain
  returns -EAGAIN. Correcting QWrite permits normal delivery. Distinguish
  transient snapshots from persistent stalls; no hardware fault observed.

- [ ] **defer: injected failures** Run `sh debug/axe-event-audit.sh`: invalid block WP (32) masks
  block notifications; invalid signal ID (96) is counted and the next
  signal is consumed. serve checks dreq, not invalid. In both cases the
  post-serve check changes 0 or ring_pending -EOVERFLOW to -EIO.
  Preserve prior errors and report event type/count during LIVE. Mock
  registers only; later teardown checks may change final rc. No TS loss
  inferred from notification handling alone.

- [ ] **RF: live trace** Run `sh debug/axe-dreq-audit.sh`: 4096 aligned pointer pairs x
  65 levels per channel. Vendor-style inclusive wrap in axe_fill gives
  one less than modulo distance on all 2016 wrapped pairs. At level 30,
  distance 33 writes 16 unwrapped vs no write wrapped; 40 writes 20
  vs 19. fixes counts attempts, including unchanged and lower values.
  Check real WP alignment, level write semantics and fixes deltas before
  changing this heuristic. Static MMIO only, not evidence of packet loss.

- [ ] **defer: injected failures** Optional diagnostic coverage: sh debug/axe-dma-guard.sh flips
  one bit at each padding byte in host buffers. Both 64-byte guards
  detect all changes on all channels. The other 3520 bytes before
  PID_OFFSET are filled but not checked (exit 1). Consider checking
  PID_OFFSET - TP_INPUT on clean shutdown only. No DMA fault observed.

- [ ] **launcher** Run `sh debug/axe-service-health.sh` (RC5 exits 1). Repeated
  axe-satip start with a matching process returns success even with
  simulated LIVE failure (0 -5), inactive LIVE or disabled SEC. Check
  both driver states before reporting success, without requiring feeds
  or locks at idle. Report degraded state, do not force a restart.
- [ ] **launcher** Run `sh debug/axe-service-disable.sh` (RC5 exits 1). After
  MINISATIP=no, check overwrites the launch PID with disabled. Both
  check then stop and restart (implicit check) skip signalling the old
  process but disable SEC and LIVE. Plain stop passes. Keep check
  read-only and preserve process tracking until termination is verified.
  Host launcher with simulated process, signals and procfs only.
- [ ] **launcher** Run `sh debug/axe-service-stop.sh` (RC5 exits 1). With an SEC
  write failure live_stop returns failure and retains the live marker
  but skips the LIVE stop request. Retry succeeds on writable stand-ins.
  Attempt both shutdown steps, preserve errors and verify actual state.
  No DMA or procfs modeled. Also audit reboot/halt: they set shutdown
  before stop, so an aborted stop leaves start/restart blocked. Define
  explicit recovery without bypassing a shutdown still in progress.

- [ ] **launcher** Run `sh debug/axe-service-retry.sh` (RC5 exits 1). Model early
  CKGA reservation/mapping failure (-EBUSY/-ENOMEM) before DMA or XP70.
  Real service_write and transport_worker with synchronous mock probe:
  stop returns success but retry returns -EBUSY without probing and one
  module reference remains. Clean start/stop/restart releases both refs.
  Distinguish proven clean early exits from unsafe teardown explicitly,
  not by errno. Preserve pinning on uncertain hardware state. No live
  MMIO, thread scheduling or unload tested.
- [ ] **defer: injected failures** sh debug/axe-xp70-release.sh: mock final reset timeout after
  DMA binding retains the rings but releases the XP70 register region.
  Review retaining that reservation until power cycle on uncertain
  reset. No actual second claimant observed. The quad_test retention
  branch replaces -ETIMEDOUT with -EIO for both final reset timeout and
  unsafe STFE timeout. Preserve the underlying cause in diagnostics
  without relaxing the DMA retention or restart interlocks.

Finish the vendor comparison first, then review the shared DVB and service
paths together before selecting RC6 changes. Keep hardware-only gaps explicit.

```sh
sh debug/axe-transport-audit.sh ../../Jalle19/satip-axe/firmware/idl4k.bin \
  out/sh-sh4--musl--stable-2025.08-1/bin/sh4-linux-objdump
```

- [x] **baseline** Static reference: Jalle19 rcS default axe_dmxts, not the demuxts_old
  variant. Module sizes are consistent with .13, not proof of binary identity.
  The 0x3db000-byte allocation (.init.text 0x150, dmxts_open 0x68e) matches
  RC5's 21504 x 188 bytes per ring.
- [x] **baseline** Overflow bit: dmxts_open passes 1 at 0x75c. STPTI_BufferSetOverflowControl
  inverts it via tst/movt at 0x39f16/0x39f1c. The HAL stores zero at +116;
  stptiHAL_BufferSetThresholdAndOverflow sets bit 31 at 0x51242, matching
  AXE_THRESHOLD in quad-combo.h. No evidence here for flipping that bit.
- [x] **baseline** For 188-byte TS with signal attached, both program 0x80000524.
  STPTI_BufferAllocate saves 7 at 0x37836, multiplies by protocol size
  (0x4ca42: byte 0xbc) at 0x3791c and calls BufferSetThreshold.
  dmxts_open associates the signal at 0x700; BufferAssociator stores
  the signal field at +152 (0x52b88). Without a signal the HAL uses
  0x7fffffff instead of the threshold for the low 31 bits.
- [x] **baseline** Separate read policy: readTsPackets computes pointer distance across
  wrap, returns zero for <= 0xa48 bytes (14 packets), caps a copy at the
  ring end and request length, and wakes a waiter below 0xf6c bytes left.
  This is not a DMA threshold. RC5 drains any consistent positive count
  into the DVB path, not directly into userspace. axe-ring-audit.sh tests
  these boundaries, stale aligned pointers, counter wrap and overrun.
- [ ] **open: policy** Check overflow recovery: RC5 full only counts samples with exactly
  OUT_PACKETS - 1 pending. A stable count delta >= OUT_PACKETS returns
  -EOVERFLOW before full increments and exits the shared drain loop.
  Not evidence of an overflow in the recorded CC failures.
- [x] **baseline** axe_dmxts slotAllocate (0x840) scans 64 entries, returns -1 on
  duplicate in that table, allocates, links and sets PID before publishing
  the entry. slotFree (0x4a0) checks the PID, clears, unlinks and frees.
  This is not a statement about separate opens or the axe_dmx API.
  RC5 shares one slot across DVB feeds on the same adapter by reference
  count. Keep this distinction; do not reject a second DVB subscriber.
- [x] **baseline** axe-feed-audit.sh checks the published STFE bitmap against applied
  slots for all 16 lock masks. With LIVE enabled, 64 owners of PID 0x1fff
  on each adapter in turn, 63 closes and replacement with PAT before the
  next sync passed. Host test uses simulated registers; does not test DMA
  visibility or data delivery. Both offline/reset failures above remain.
- [ ] **NIM: feeds** axe-feed-audit.sh: simulate live_regs=NULL and service_rc=-EIO
  before closing 12 feeds (shared PAT plus video per adapter). All
  closes return success, but service_show still reports 8 PID slots,
  removes unchanged. Online control reports 0. Controller stop clears
  ownership, not the transport fault. Distinguish stale owners from
  active clients in diagnostics; retain axe-dvb error interlocks.
- [ ] **NIM: feeds** axe-feed-audit.sh: reopen PIDs 0 and 63 in reverse order before
  sync, then swap back. With production tp_bind/set_pid and mock MMIO,
  after updating slot 0 both enabled slots match the same PID and the
  other PID is absent in 8/8 transitions. The middle 62 remain unchanged;
  final tables and STFE admission are correct. Consider preserving slot
  assignments for retained PIDs. XP70 packet behavior not measured.
- [ ] **defer: injected failures** axe-feed-audit.sh: simulated single lost write replacing PID 63
  with 5101 in an active slot. Lost disable: PID changed while enabled
  and final readback passed on 4/4 channels. Lost PID or final enable:
  sync_filters returned -EIO on 4/4 each. By inspection serve exits and
  tp_inputs clears admission for all channels, not only the failing one.
  Check XP70 disable requirements before adding a readback. No observed
  MMIO loss on hardware or evidence of a link to sustained CC gaps.
- [ ] **10: filters** axe-section-restart.sh: Linux 6.12 dmxdev.c feed_restart selects
  the first same-PID section filter with state >= GO, including DONE and
  TIMEDOUT. After another filter stops, feed_start resets this peer to GO
  if it precedes the running peer. Reversing their indices preserves the
  terminal state. An injected -EIO from start_filtering is also lost:
  feed_restart returns 0 and the peer remains GO. Host test uses actual
  restart/start functions with stubbed feed and state setter. Verify real
  DMX_ONESHOT delivery and timeout error consumption separately before
  deciding on a DVB-core patch; this does not explain raw TS CC gaps.
- [ ] **10: filters** Same test: full AXE software filter pool (64), two EIT filters
  sharing a stopped feed. Adding a third returns -EBUSY. Recovery tries
  start_filtering twice; Linux rejects the second call before start_feed
  if the first succeeds. With persistent injected -EIO both reach the
  driver stub and both peers remain GO despite is_filtering=0. Actual
  Linux pool allocator, allocation error branch and section start; no
  evidence of this double failure on AXE hardware.
- [x] **baseline** axe-section-audit.sh uses the build's dmxdev.c selection branch and
  dvb_demux.c packet functions with host callbacks. Linux shares a section
  feed by PID alone. DMX_CHECK_CRC is set on creation: two matching filters
  receive a corrupt PAT twice in total if the unchecked one starts first,
  zero times if checked first. Valid PAT reaches both. Restarting section
  filtering also clears partial assembly and pusi_seen in dvb_demux.c.
  Payload-only CC mismatch sets a discontinuity flag but delivers payload.
  This reproduces core behavior, not a vendor CRC comparison or an RF gap.
- [x] **baseline** Same PID stop/start before sync on each adapter requests the last-feed
  DVR flush but does not rewrite an unchanged hardware slot. The host stub
  counts requests, not flushed bytes. No DMA queue is simulated.
- [x] **baseline** Vendor axe_dmx negative helper 0x1760 tests section bytes 0,3..17
  subject to length; it accepts a difference on any selected bit, including
  across two buffer spans. See callers 0x2074/0x2166. Linux 6.12 maps the
  same byte positions and ORs the negative differences after invert_mode.
  Host section audit covers split synthetic EIT p/f (0x4e), service ID,
  unchanged/changed version, CRC corruption, CC loss and filter restart.
  Partial assembly does not survive restart; not a hardware retune test.
- [ ] **open: policy** Vendor CRC: stptiHAL_SlotSyncDiscardOnCRCError 0x4f500 walks
  associated filters and clears slot byte +33 bit 0 if a matching filter
  has field +68 zero. FilterOverrideSSI 0x53de0 can change that field.
  Trace actual defaults and any subsequent per-filter discard before
  claiming equivalent or different mixed CRC behavior.
- [ ] **open: queue boundaries** axe-ring-audit.sh: live_feed last stop requests DVR flush, but
  same-PID reopen by a new owner before drain in the same tune epoch
  forwards seven pre-stop packets to the batch stub on 4/4 adapters.
  Drain while closed or advance epoch: 0/4. All three peers unaffected.
  Mock descriptors, not client delivery. Verify with a real DVR reader
  and decide whether last close needs an adapter-local queue boundary.
- [ ] **RF: live trace** Check read pointer updates and actual mixed section/PES delivery.
  axe_dmx has separate
  slot allocation (0x8c0, including SlotSetCCControl) and TS tap (0xf80)
  paths. Compare filter teardown and CRC against RC5 fast and software
  demux paths.

## RC 100 review of a966c66b

Source and host checks only. The existing staging directory is not an RC.

- [x] Shutdown and bundled writer wrappers share the maintenance lock.
  Host shell checks: sh debug/test-nand-lock.sh. Verify axe-power daemon
  inheritance through the delayed reset on SH4. Raw MTD access bypasses it.
- [ ] FLEX now serializes MTD reads with data refresh. Verify concurrent
  reads, busy mounts, RO enforcement and recovery after partial writes.
  The reboot path still needs a successful unmount. Confirm backup and
  recovery before testing; never use a production unit as a fault fixture.
- [x] Host simulation of axe-nand repair data: prompt, watchdog, device
  identity, RW and already-RO mounts, failed or ineffective remount, reboot
  flag, uncorrectable data, erase failure, readback mismatch and final status.
  The FLEX callback is simulated. Firmware refresh has function-level tests
  only; neither replaces hardware validation.
- [x] Report disabled, waiting and stale states. No NTPD_OPTS means no
  automatic scan, including with the stock CFGVER 20 template. Recheck on
  hardware without network time, after reboot and after maintenance.
- [ ] Verify the actual playlist URL from desc.xml on a migrated receiver.
  Check local /playlist with and without /etc/sysconfig/playlist, port 80
  after stop/restart and external -p passthrough. No /media listing.
- [x] Host checks: test-gain, test-report, test-satip-modes, test-nand-health
  and simulated NAND refresh with UBSan passed. Migration previews for both
  supplied templates were idempotent and preserved network settings. This
  does not test arbitrary user configuration, installation or rollback.
- [x] Compared configs/rootfs.list with out/clean/out/userspace: 344 BusyBox
  link entries, no missing explicit applets or userspace files, 24 web
  assets. Recheck the new image, including executable versions on SH4.

## Evidence from .3

- [x] 100-rc1 USB quad SCR (axe100-scr.h61RKo): 540 s, 23 FE4 retunes,
  27 captures, PASS without warnings. Same image minisatip process throughout,
  no CC gaps or SEC send errors. CPU busy 46.25% (XP70 worker 5.71%,
  minisatip 39.22%), TX 2784.2 MiB. All five bandwidth samples reported
  zero buffered and dropped. This is not a wall power measurement.

- [x] 100-rc1 USB boot: NAND 20, four frontends, minisatip from /sbin,
  runtime watchdog, USB and JFFS2 RW. Health record at 07:30:04 UTC:
  FW1 CRITICAL (377 corrected, 1 failed), FW2 OK (0/0), data WARNING
  (14 corrected, 0 failed). FW1 header OK, payload CRC BAD on both scans;
  failed payload page NAND 0x01390800 (slot offset 0x00f70800). Repeat:
  FW1 corrected in 145 vs 146 blocks; data 13 corrected in two blocks.
  Micron 2cf1809502, ONFI 10, required 4/512, active 1/256.

- [x] Stage 117 USB boot: CFGVER 20, SSH, DHCP/static network as configured,
  runtime watchdog, USB RW and four frontends. NAND data was RO in that test.
- [x] Stage 117 plus RAM NIM 117-pid64: 256 adds/removes, PAT and last-slot
  video on each adapter. Four concurrent streams, 11 retunes, 15 captures,
  270 s, no test warnings or PID exhaustion in the supplied log.

- [x] Stage 119 USB direct1: NAND 20 settings without -u survived sync and
  reboot. FE1 on LNB1, Astra 19.2 E: six 20 s captures (ARD, ZDF, 3sat,
  SPORT1, RTL, ARD). All four levels, expected IF and TSID, 692950 packets,
  no CC, sync, header or SEC errors. ARD to ZDF kept sent=4.

- [x] Stage 119 USB direct1: FE2 on LNB2 passed the same six captures
  across all four Astra levels. Expected IF and TSID, commanded=lock=2,
  high=2 only in high band. ARD to ZDF kept sent=14. No CC, sync, header
  or SEC errors in 768137 complete packets; 3sat ended with 64 extra bytes.

- [x] Stage 119 USB direct1: FE3 on LNB3 passed all six captures across
  all four Astra levels. Expected IF and TSID, commanded=lock=4, high=4
  only in high band. ARD to ZDF kept sent=24. Across 772860 packets,
  no CC, sync, header or SEC errors and no trailing bytes.

- [x] Stage 119 USB direct1: FE4 on LNB4 passed all six captures across
  all four Astra levels. Expected IF and TSID, commanded=lock=8, high=8
  only in high band. ARD to ZDF kept sent=34. Across 772861 packets,
  no CC, sync, header or SEC errors and no trailing bytes.

- [x] Stage 119 USB direct1 negative control: only LNB4 connected, FE3
  selected. All six 20 s requests returned zero bytes, each snapshot
  showed lock=0 and sec_send_errors stayed at zero. The positive reception
  script reported FAIL as expected. No concurrent FE4 stream was tested.

- [x] Stage 119 USB direct1 (cpu10 path without DMA CC probes) + verified
  mini119c RAM override: quad SCR on 1210/1420/1680/2040 MHz, 540 s,
  23 FE4 retunes, 27 captures (VSSKTo). PASS without warnings, zero SEC
  send errors, CPU busy 51.11%, TX 3013.1 MiB. Standard launcher restored.

## Evidence from .13

- [x] 100-rc1 manual NFSv3 TCP mount, DVB stopped, runtime watchdog off,
  JFFS2 remounted RO. All five ECC-processed partition dumps had expected
  sizes; two FW2 reads compared identical. File TAR listed successfully;
  SHA256SUMS verified. FW1 is damaged evidence. No OOB, reserved BBT or
  SPI in these dumps. Recovery and restore not yet validated.
  Post-backup FW2: both CRCs OK, 99 corrections in 64 blocks, no failures.
- [x] .13 RC1: interactive FW2 preflight reached the confirmation prompt
  after verifying 64 blocks (8 MiB). Answered NO; data stayed RO and
  erases/markers/errors stayed 0/0/0. No write or recovery test. The full
  slot dump is not a standalone NAND image accepted by upgrade-fw.
- [x] .13 RC1: repeat FW2 preflight refused block 7 before erase.
  Read-only comparison found intermittent corrections at block/page
  10/62, 96/12 and 7/29; no data or OOB mismatch. Full slot matched backup.
- [x] .13 USB a273b31d: three identical FW2 reads, 99 corrections across
  64 blocks. Confirmed refresh: FLEX erases=64 markers=0 errors=0.
  Final verification and separate check: both CRCs OK, 0 corrected/failed.
- [x] .13: cmp confirmed all 32 MiB of refreshed FW2 matched the external
  pre-refresh backup. NAND bootability has not been tested.
- [x] .13 USB: stopped SAT>IP, remounted data RO, axe-nand verify data
  returned three identical reads, blocks 73 and 267, FLEX counters 0/0/0.
- [x] .13 USB: fresh external dump matched, TAR listed. Data refresh of
  blocks 73 and 267 raised FLEX erases from 64 to 66, markers from 0 to 2,
  errors 0. Three identical RO reads without corrections or failures;
  cmp matched the entire pre-refresh data dump.
- [x] .13 USB reboot: automatic and manual scans both reported FW2 and
  data OK (0 corrected, 0 failed), data mounted RW. The same four JFFS2
  CRC notices persisted. FW1 remains CRITICAL (one uncorrectable error,
  bad payload CRC). This did not test a NAND boot.

- [x] 100-rc1 initial SCR (axe100-13.cIfnxP): slots 0-3 at
  975/1025/1075/1125 MHz, 540 s, 23 retunes, 27 captures, clean PASS.
  CPU 44.22%, XP70 worker 5.30%, minisatip 37.72%, TX 2562.8 MiB.
  Two B0 completions, no SEC send errors.
- [ ] 100-rc1 JESS UB1-4 (zYLh70): 540 s, 23 retunes, 27 captures.
  FAIL: ARD video/audio each had one CC gap (packets 23012/23018;
  video in sample 6). No other gaps in manual check. CPU 45.00%,
  no SEC send errors. Repeat FUUZBn (same duration and load): FAIL, one
  ZDF video CC gap (PID 17de, packet 34233, sample 6), no other gaps
  across 27 captures, CPU 44.63%, no SEC send errors. Sample times are
  per capture: ZDF starts 2 s after ARD. Neither run showed later gaps;
  investigate staggered startup separately. Keep the 5 s limit unchanged.
- [x] 100-rc1 Fuba DEK 584 SCR UB5-8 (2HhuqS): 1175/1225/1275/1325 MHz,
  slots 4-7 on adapters 0-3. PASS: 110 s, 3 retunes, 7 captures, expected
  TSIDs, no gaps or SEC send errors. CPU 43.12%. Launcher restored SCR
  UB1-4 (PID 959); no further capture on those slots in this test.

- [x] 100-rc1 USB: CFGVER 15, SCR 975/1025/1075/1125, four frontends,
  runtime watchdog off. Userspace checks passed including both HTTP pages,
  OpenSSL and 0 dB gain. oscamd running; no ttyUSB devices to test aliases.
- [x] Both RC1 receivers report Micron 2cf1809502, ONFI 10, required 4/512,
  active 1/256, BBT pages 65472/65408 v1 and no reported bad blocks.
  .13 scan corrected/failed: FW1 111/1 CRITICAL, FW2 99/0 WARNING,
  data 3/0 WARNING. FW1 header OK, payload BAD on both scans; repeat
  110/1, failed payload page NAND 0x009c8800 (slot offset 0x005a8800).
  FW2 header and payload OK with corrections across 64 blocks.
- [ ] .13: investigate JFFS2 data CRC failures at 0x0217f6f0 and 0x0225cfb8
  separately from known inode CRC failures at 0x009397ec and 0x0093b7ec.
  Current inode candidates: m3u.txt (6 v24), satellites/5.tlist (15 v2),
  services.json (3 v85, both inode failures). All four following pages
  read as FF. Both data CRCs reproduced: m3u.txt offset 16384, 709/913
  compressed bytes beyond the boundary; 5.tlist offset 0, 15/19 bytes
  beyond it. Current paths do not establish which versions are in use.
  Verify external backups before maintenance.
  Host helper: `python3 debug/axe-backup-100.py RECEIVER` with RC1 USB,
  idle tuners, no bad blocks and data already mounted RO. Private output
  under HOME: two ECC-processed reads per partition and a file archive.
  No SPI, OOB or reserved BBT. PARTIAL/UNVERIFIED is evidence only, not a
  recovery image. SHA256SUMS checks local bytes, not recoverability.

- [x] Stage 119 USB boot: CFGVER 15, SSH, static IP, USB and NAND data RW,
  all_rw=Y, four frontends. Runtime watchdog off.
- [x] EN50494 and EN50607 without PIN on slots 0-3 at 975/1025/1075/1125 MHz.
  RAM sec5: 270 s JESS repeat passed with 11 retunes after an earlier ARD
  startup CC warning. Subsequent SCR tests used a fresh boot.
- [x] RAM cpu10 + mini119b, SCR: 540 s, 23 retunes, 27 captures, four B0
  completions and no SEC errors. ZDF audio/video CC warnings at second 3;
  no later gaps reported. CPU busy 52.99%, TX 2925.8 MiB.
- [x] SCR with mini119c and RAM gap1 (cpu10 with DMA audio/video CC probes):
  three 540 s runs, 69 retunes, 81 captures, 53,499,723 DMA packets.
  No CC errors on monitored PIDs or in captures, no ring overflows or SEC
  errors. One partial final packet (28 bytes at curl timeout). CPU busy
  50.33%, 50.08%, 50.76%. The probes are not part of the production build.

## Userspace compatibility

Compared the rootfs inputs of Jalle build 25 (a9397ccf) and legacy-2.6
(0acb57da) with the unpacked axe119-report1-tcp-usb.zip initramfs.
Presence below does not establish runtime or command-line compatibility.

- [x] compat1: compared BusyBox configuration with 1.26.2; verified all
  344 generated applet names in the image. Restored ash history (255 entries,
  1024-byte lines, SAVEHISTORY and HISTFILESIZE; SAVE_ON_EXIT off), RANDOM,
  ash help and thread display. Not a 1:1 port: retain AXE init, power and
  watchdog handling, key-only SSH and no Telnet or FTP server.
- [ ] Verify /root/.ash_history across successive SSH sessions and confirm
  reboot clears it. Recheck module loading, mounts, network and shell scripts.
- [x] Packaged: chronyd, chronyc, ethtool, nano, addr2line, iperf3, oscamd,
  nandwrite2, senddsq, sftp-server and minisatip. Dropbear multi-call
  links: dropbear, dbclient, dropbearkey, dropbearconvert and scp.
- [x] compat1: verified /sbin/{dropbear,senddsq,minisatip}, /usr/bin/{scp,
  dropbearkey,openssl} and all 24 minisatip web assets in the USB image.
- [x] Port build 25 axe-settings and i2c_mangle gain mapping to STV6120
  registers 0x01/0x0b. Host tests: `sh debug/test-gain.sh` and
  `sh debug/test-report.sh`. Previous stage 119 reception tests used
  fixed 16 dB even when the configuration requested 0 dB.
- [x] .3 100-rc1: userspace executables present, OpenSSL 3.5.10 runs,
  ash history present, 0 dB gain. Both status.html and satfinder.html
  passed installation and HTTP checks via eth0.
- [x] .13 RC1: userspace checks including HTTP and 0 dB gain passed.
  Concurrent SCR passed (540 s, 23 retunes). Both JESS runs reported
  continuity gaps at 6 s; neither is a clean pass.
- [ ] .13: verify warm module reload at 0 dB.
- [ ] Test launcher restart, RAM overrides and legacy custom scripts on SH4.
- [x] Source comparison: axe-report provides snapshots, not the legacy
  axe-debug reset, STAPI/PTI controls or axehelper wait, I2C decoder, scan
  and register access. Do not port raw bus writes into the support tool.
  Keep proprietary main_axe.out and its driver stack out of the DVB path.
- [x] Source comparison: axe-hotplug dispatches block and tty events to
  axe-media and axe-tty instead of sd-hotplug.sh and tty-hotplug.sh.
  Configured serial aliases must start with ttyUSB. Test attach/remove on
  hardware below. Boot uses BusyBox ntpd via axe-time, not chronyd.

## Hardware coverage gaps (non-blocking)

- [ ] Direct C+D only (`-e 2,3`): tune different transponders on SAT>IP
  `fe=1` and `fe=2`. Verify adapter 2 then 3 in /proc/axe_tune, lock masks
  4 then c in /proc/axe_sec, and uninterrupted D after stopping C.
- [ ] Fixed feeds, SAT>IP RTCP after PLAY: request Hotbird src=2 on
  adapter 2 with the map below, with and without fe=3. The AXE sources
  patch maps src=2 to local position 1 in ad->tp.diseqc; describe_adapter
  reports this local 1 during PLAY instead of client source 2. Verify
  src=2 in SES1 while retaining local 1 for tuning and mux reuse. Static
  review only; not evidence of wrong RF selection or TS loss.
- [ ] Fixed feeds: test `-e 0-2 -A 0:0:0,0:1:0,1:2:0` on Astra/Astra/Hotbird.
  Verify two different Astra transponders plus one Hotbird transponder
  concurrently, no fallback to Astra for another Hotbird transponder,
  rejection of `src=2&fe=1`, and retunes between positions without a pin.
- Switching between satellite positions: external testing needed for
  committed/uncommitted DiSEqC and mini-burst. Record the switch model,
  port mapping, expected satellite and `axe-report --watch` output.
- Physical Quattro LNB: the fixed-output multiswitch test verifies routing,
  not electrical operation with a Quattro LNB.

## Still required

- [x] Compare wall power (W) on Linux 2.6 with original AXE drivers vs
  Linux 6.12 with our drivers. Use the same receiver, PSU, LNB setup,
  peripherals and channels. Average over equal intervals after settling;
  use one distinct transponder per active tuner. On the LAN host run
  `python3 debug/axe-power-test.py RECEIVER` with an external wattmeter.
  Stop other clients and confirm idle first. Each step settles for 30 s,
  then measures TS throughput for 60 s. Enter average watts at the prompt.

  | Load | 2.6 original (W) | 6.12 RC1 (W) | 6.12 RC4 (W) | RC4 TS (Mbit/s) |
  | --- | ---: | ---: | ---: | ---: |
  | Idle (no streams) | 9.5 | 14.9 | 9.2 | 0.00 |
  | 1 stream (A) | 14.3 | 17.3 | 14.0 | 8.77 |
  | 2 streams (AB) | 15.5 | 18.2 | 15.5 | 21.09 |
  | 4 streams (ABCD) | 19.4 | 19.7 | 19.4 | 38.15 |

  .3 RC4 USB, SCR input 1: initial standby confirmed (standby=Y,
  standby_fault=N, open_mask=0, idle_pm=Y). TS rates differ between runs.

  .3 USB measurements: Jalle original (0, 9.84, 23.01, 47.14 Mbit/s)
  vs 100-rc1 (0, 12.97, 25.23, 39.42 Mbit/s) after the isolation test.
  Initial RC1 and Stage 116 idle readings were 14.6 W.
  Separate RC1 isolation run: SAT>IP stopped 14.9 W, DVB unloaded
  14.9 W, both STV0900 in standby 13.4 W, registers restored 14.9 W.
  The five-step drop is diagnostic only, not a production idle result.
  .3 SCR C -> C+D -> C: both Jalle and the idle2 RAM trial measured
  15.2 -> 16.7 -> 15.8 W, at 14.33/17.52/14.33 and 14.30/17.84/14.28
  Mbit/s respectively. The two-step difference is not unique to Linux 6.12.
- [x] .3 RC4 USB, SCR input 1: wall power returned automatically from
  19.4 W to the initial 9.2 W after closing all four streams (ABCD -> idle).
- [ ] Verify alternate shared inputs LNB2 through LNB4 on hardware for
  SCR and JESS. Start a non-master alone, add and drop the master, then
  check all four TSIDs and last-close power-off. Host parser tests only:
  `sh debug/test-satip-modes.sh`.
- [ ] Check tuner power and remaining board draw before release. Verify
  standby and wake under shared-chip operation and after the last stream.

- [ ] Verify on-device NAND health after NTP sync with CROND off, including
  syslog warnings, persistence across reboot and no scan on a read-only
  mount. Coordinate the flash updater with /var/run/axe-nand.lock.
  Host fixtures: `sh debug/test-nand-health.sh`.
- [ ] Validate manual NAND refresh on expendable hardware with backup:
  firmware CRCs, data RO remount (no unmount), cleanmarker preservation,
  refusal on uncorrectable errors, reboot and compare files and ECC.
  Host simulation: gcc -O2 -fsanitize=undefined -fno-sanitize-recover=all debug/test-nand-repair.c -o out/test-nand-repair
  then run out/test-nand-repair.

- [ ] .13: verify OSCam functionality and USB serial aliases with hardware.
- [x] Compare `axe-report | grep -E 'nand_info=|^mtd[0-9]'` on .3 and .13
  after USB boot. ONFI 0 means no parsed ONFI data; required 0/0 means
  unknown. ECC pairs are correctable bits / bytes. Counters reflect reads
  since registration, not a full scan or a count of unique damaged cells.

  Keep the boot format unchanged. ID 2cf1809502 is required for RW and
  suggests optional Micron on-die ECC. Legacy a9397ccf nand_base.c excludes
  IDL4K from automatic activation. Linux 6.12 nand_micron.c tests by toggling
  the feature; FLEX does not allow this. U-Boot rev47 booted our Hamming
  FW2 (1/256, OOB 40..63); stronger format support is unverified.
  Micron 4/512 uses OOB 8..15 in each 16-byte section, conflicting with
  the existing JFFS2 marker at 2..9. For a future data-only migration,
  evaluate software BCH on a disposable image with separate ECC handling
  (one shared chip today), preserving boot partitions, BBT and bad-block
  markers. Require backup, restore and rollback tests before hardware use.
- [ ] Repeat SCR -> JESS -> SCR without reboot on the release candidate.
  Verify lock, transport IDs, CC, PID continuity and concurrent recordings.
  Investigate any midstream loss (earlier Stage 119 SCR ZDF gap at 128 s).
  Check JESS PIN and high user bands on hardware. 13 V-only mode is not implemented.
- [ ] Recheck midstream losses on .13 without DMA CC probes on the final image.
  Earlier SCR run BPmnIK had an ARD video CC gap at 64 s and a multi-PID
  interruption in tagesschau24-9 at 11-12 s (PCR step 670 ms). Neither
  reproduced with probes; the source of the losses remains unknown.
- [x] Stage 119 RAM tests, Astra 19.2°E via Kathrein EXR 1512: four
  independent feeds with FE4 retunes (matrix1), then all 16 tuner/plane
  routes with fixed switch outputs (quattro1). No CC gaps in either run.
  A physical Quattro LNB was not tested.
- [ ] Release image: repeat conventional SAT (no -u, -j or -Q) with four independent feeds
  simultaneously. Check H/V and low/high tone. Retune within the same
  band and across bands, close one FE and check CC on all three peers.
  Confirm voltage off at shutdown. Repeat SCR and JESS on the same build.
- [ ] Disclose untested multi-satellite switching and physical Quattro LNB
  operation in the release notes.
- [x] `sh debug/axe-report-audit.sh`: all nine idle, STV6120, DVB
  probe and Quattro fixtures retained; all three SEC transfer failures
  distinguishable and all four transport fixtures retained. Report
  includes idle_pm and per-sample standby, standby_fault and open_mask.
  `sh debug/test-report.sh` checks filtering, missing nodes and watch mode.
- [ ] Verify axe-report on SH4 during recording and check report redaction.
- [x] Compared build 25 and legacy-2.6 defaults and init paths with release
  100. See [upgrade notes](README.md#upgrading-from-linux-26). Neither boot
  path mounts a control volume. Hook and cron markers are inactive; key-only
  SSH requires existing NAND keys. No automatic CFGVER conversion.
- [x] Module import checks the running release, name, vermagic and dependency
  index before activating RAM updates. NFS_SHARE uses NFSv3 TCP with locking;
  NFSD and the USB export client are separate settings. Cron waits up to
  30 s for configured ntpd; NAND scheduling uses ntpd events, not crond.
- [x] Host tests: debug/test-config-migrate.sh, test-gain.sh,
  test-satip-modes.sh, test-report.sh, test-nand-health.sh and
  test-playlist.sh with native BusyBox httpd.
- [x] Separate NAND opt-ins for root crontab import and boot hooks.
  Host fixtures: `sh debug/test-startup.sh`. No implicit USB activation.
- [ ] On SH4 check default-off, explicit early/late hooks, localboot fallback,
  cron after time sync and recovery suppression with harmless RAM markers.
- [ ] Test backup/restore and migration with explicit RO maintenance,
  SSH after reboot, module import and NFS reconnect on the candidate.
- [x] [Kernel delta review](kernel/AUDIT.md) against the STM priority
  findings, including the 6.12.122 SH4 build. Hardware gates below remain open.
- [ ] Check cold and warm boots, including without prior U-Boot network
  activity. Verify stable MAC, link, SSH and Ethernet transfer integrity.
- [ ] Exercise boot and runtime watchdog expiry separately on a recovery-ready
  test unit, outside NAND maintenance. Check reset, recovery and normal reboot.
- [ ] Repeat idle and sustained SSC1 reads under console and network load.
  Check IRQ progress, timer progress, timeouts and empty IRQ diagnostics.
- [ ] Test USB hotplug and safe eject on both ports, including USB serial
  alongside storage. Leave the recovery medium available.
- [ ] Run extended multi-client TS recording under Ethernet load on the
  release build. Check TSIDs, continuity across peer retunes, DMA ring
  counters and network errors. Keep startup and midstream findings separate.
- [x] Integrated upgrade-fw based on the Stage 116 tool. See
  [Jalle19 #117](https://github.com/Jalle19/satip-axe/pull/117).
  Host tests: debug/test-upgrade-fw.c and debug/test-upgrade-fw.py.
- [x] Flash audit (source and host only): checked RC1 NAND and USB images
  with the host updater and USB script generator. Both rejected the opposite
  target; the USB script matched byte for byte. SH4 updater cross-compiled.
  Simulated device rejection, erase failure, short write/read, mismatched
  data, corrected ECC, inconsistent EUCLEAN and EBADMSG. Lock tests passed.
  This does not establish a working bootcmd, actual MTD geometry, watchdog
  state, recovery path or bootability after a slot write.
- [ ] Verify upgrade-fw on expendable hardware before rollout. Validate
  the image in RAM before erase, target geometry, bad blocks, available RAM,
  watchdog, RO maintenance, readback and failure handling. Never infer the
  target slot from .3; verify bootcmd, updatefw, mtdparts and recovery on .13.
- [x] Clean RC2 build from 0dce5a32 with cached sources. Verified distinct
  USB/NAND names and markers, ZIP contents, script CRCs, fatload filename,
  checksums, NIM version, startup scripts and embedded updater.
  SHA256 for this build only:
  - satip-axe-100-rc2-usb.zip: `0891f5ab0e06ec33b572eb654114e9047123aecf2afc0af6ac6cc4e02e53a9d6`
  - satip-axe-100-rc2-usb.fw: `cd635781a5d08909e6b35347692ecff6355fd060edc1341aa6222eefdbb6c9a7`
  - satip-axe-100-rc2-nand.fw: `726a2f8839461f3684f5b1bcf38116dcb11d48cad4b13ee5c6ff36be999aeafe`
- [x] .13 RC2 USB boot with long FAT filename: USB marker 100, NIM
  100-rc2-21504, NAND config 15, SCR UB1-4 autostart, four frontends,
  0 dB gain, NTP and SSH. check-userspace.sh passed including both HTTP pages.
  The four previously recorded JFFS2 CRC errors remain at the same offsets.
- [ ] Confirm cold power-on if not already tested.
- [x] .13 RC2 direct NAND check: FW1 corrected=110 failed=1 payload=BAD;
  FW2 payload=OK and data both corrected=0 failed=0. No bad blocks reported.
- [x] Do not flash RC2. Both packed initramfs archives placed upgrade-fw
  before /sbin. RC3 (6a01ef17) checks parent order at build time. Checked
  both packed RC3 archives in extraction order; no missing parents.
  USB ZIP SHA256: `633966db1b2bc87104cd7ee7bef39ea57fa1ac202b0dc58ac2fefdb93d6e177b`.
  NAND SHA256: `ce6fe7d544d3a503c1c42baaca4d91e20b445819585f9ccd1edc39f79a0d4e6a`.
- [x] .13 RC3 USB: NIM 100-rc3-21504, /sbin/upgrade-fw executable and
  usage confirmed. Matching NAND image passed on-device RAM validation
  (13668008 bytes, raw 24309284, SHA256, CRCs, gzip, SH32). No slot tested.
- [x] .13 RC3: two identical SPI reads, environment CRC OK. Saved bootcmd
  runs updatefw before booting FW2. Read-only FW1 plan passed: offset
  0x00420000, zero bad blocks, 256 erase blocks, 6674 pages, 13668352
  bytes planned for verification. No flash writes performed.
- [x] .13 RC3 FW1 write: strict readback rejected one ECC correction
  despite identical bytes. Scan located it at partition offset 0x00a19800.
  Refreshed only block 80 (257 total erases, zero errors). Independent
  upgrade-fw verify matched 13668352 bytes without ECC corrections or
  failed pages. FW1, FW2 and data passed axe-nand check.
- [x] .13 FW1 test boot via USB script: NIM 100-rc3-21504, no
  /etc/axe-usb-test, NAND config 15, four frontends, minisatip running.
  Post-boot axe-nand check: FW1, FW2 and data all OK, no ECC corrections.
- [x] .13 RC3 NAND: axe-nand-health --refresh replaced the historical FW1
  alert. Both --show and axe-status reported last_scan=1797508574 with
  FW1, FW2 and data OK, corrected=0 and failed=0.
- [ ] Confirm FW2 still boots without the stick. The test runs on every
  boot with the test idl4k.scr installed on USB. Keep the recovery ZIP.
- [ ] Clean source rebuild, dependency and license review, USB and NAND image
  checksums, documented rollback, then explicit approval before flashing.
