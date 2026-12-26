# Offline Astra / Hotbird field test

Standalone USB RAM boot, not a release target. From the repository root,
use a fresh worktree and the normal build101 firmware prerequisites:

```sh
git worktree add --detach ../axe-field-101 build101
cp -R debug/diseqc ../axe-field-101/debug/
cd ../axe-field-101
patch -p1 -F0 -i debug/diseqc/build101.patch
make usb USB_DISEQC=1
```

Optional host simulation (cc, Python 3, loopback): run
`mkdir -p out` then `python3 debug/diseqc/mock.py`. Tests both port
orders, invalid PAT CRC and no signal, not the driver or physical reception.

Extract out/satip-axe-101-usb-diseqc.zip to the root of a known working
first FAT32 partition. Connect one conventional multiswitch output to
input A (not SCR). Cold boot with USB attached. No LAN or client needed.
The test init ignores stored settings, runs local minisatip on adapter 0
and does not mount NAND or NFS. If U-Boot skips USB the normal NAND
firmware can still start. LED activity alone does not confirm the test.

Allow an hour. The test runs for about 40 minutes (42 minute tester
timeout), syncs and unmounts USB and requests halt. Check AXE-DISEQC-*
on the stick for RESULT and END rc=0. Discovery misses are expected.
Each measured tune checks lock, SEC status and repeated CRC-valid PATs
with the expected transport stream ID. This is not a continuity test.
Check the mux table if transponders change.

Field run 2026-12-26: Astra 19.2E on src=1, Hotbird 13E on src=2,
all four planes each, 366/366 successful tunes, 320 position changes.
Tested firmware SHA256 (rebuild timestamps may differ):
`54b756a6f6378e9b04680351b6c864d10e33f95366c0734632d3e602eac22d77`.
