# IDL4K Linux 6.12 release gates

Stage 119 is a USB test, not a flash recommendation. Recheck all hardware
gates on the final image, including a cold boot and restart without TTL.

## Evidence from .3

- [x] Stage 117 USB boot: CFGVER 20, SSH, DHCP/static network as configured,
  runtime watchdog, USB RW and four frontends. NAND data was RO in that test.
- [x] Stage 117 plus RAM NIM 117-pid64: 256 adds/removes, PAT and last-slot
  video on each adapter. Four concurrent streams, 11 retunes, 15 captures,
  270 s, no test warnings or PID exhaustion in the supplied log.

## Still required

- [ ] .13: verify existing SSH key access, CFGVER 15, static IP, USB boot,
  data RW, all_rw=Y, OSCam and USB serial aliases. Check both boards' BBT and ECC.
- [ ] .13: first run EN50494 at 975/1025/1075/1125 MHz. Then test EN50607
  separately on supported equipment. Verify real lock, correct transport IDs,
  CC, PID continuity, concurrent recordings and return to SCR. Check JESS
  PIN and high user bands on hardware. 13 V-only mode is not implemented.
- [ ] Implement conventional independent SAT inputs. Verify board routing,
  independent power/off, H/V, low/high band tone, DiSEqC switching and
  peer isolation. An absent -u currently defaults to SCR, not conventional SAT.
- [ ] Compare legacy config/defaults, STV6210_BAMP, hooks, module imports,
  playlist/HTTP, NFS, timers and SSH recovery. Legacy shell in config is not
  executed. Test backup/restore and migration with explicit RO maintenance.
- [ ] Repeat kernel delta review against STM audit, idle workaround, WDT reset,
  I2C stress, Ethernet, USB hotplug and extended multi-client TS recording.
- [ ] Integrate and test upgrade-fw. See [Jalle19 #117](https://github.com/Jalle19/satip-axe/pull/117).
  The Stage 116 standalone tool erased before programming and verified
  directly without a temporary .old file. It is not in this image. Validate
  the image in RAM before erase, target geometry, bad blocks, available RAM,
  watchdog, RO maintenance, readback and failure handling. Never infer the
  target slot from .3; verify bootcmd, updatefw, mtdparts and recovery on .13.
- [ ] Clean source rebuild, dependency and license review, USB and NAND image
  checksums, documented rollback, then explicit approval before flashing.
