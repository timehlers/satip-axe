# Native VDR 2.8.4 on IDL4K (experimental)

Build from the repository root after building the firmware, including the
NFS package (libcap). Requires CMake, pkg-config, make, patch, curl and tar.

    AXE_OUT="$PWD/out/rc18/out" sh tools/build-vdr.sh

For the optional AXE receiver profile use
`VDR_POOL=yes PLUGINS=1 sh tools/build-vdr.sh`. The patches in `patches/`
are always applied, those in `pool/` only with this profile (H.264 scan,
ring writes, throttle and dynamic TS queues). The four-device budget is
8 MiB per device plus 40 MiB shared in 4 MiB increments, at most 48 MiB
per device. Each virtual ring spans 64 MiB for 32-bit counter rollover;
unused pages are not preallocated. The default `VDR_POOL=no` restores
the fixed 16 MiB queues.
The post-Queue-2 receiver experiment in this profile uses on-demand
producer wakeups, a per-adapter negative PID filter and ts-runs.patch.
Rebuild core and static plugins together (private class layouts changed).
Only the static dvbapi slot and recorder opt in. A run contains at most 32
already clear, contiguous payload-only packets for one PID and one receiver.
It never waits to fill a group. Active filters, a registered postprocessor,
scramble detection, EIT injection and wrap mode use single packets. The
recorder's free space and the current fill-control watermark limit the run.
The AXE POOL close line counts groups and packets handed off in groups,
not packets persisted to disk.
Flow instrumentation is confined to debug/rt22.

This is a static headless build, without dynamic plugins, keyboard, OSD
fonts or libc backtraces. The rwlock preference uses musl defaults.
QEMU can check --version and config loading, not DVB reception.
For private testing only. Do not include the binary in firmware releases.

## Optional static plugins

Run `PLUGINS=1 sh tools/build-vdr.sh` after the firmware build. This
requires Git, the firmware libdvbcsa build (`out/pkg/libdvbcsa`, from
`packages/libdvbcsa.sh`) and network access on first use. The dvbapi
plugin is built with ICAM support (`LIBDVBCSA_NEW`). The AXE build applies
`dvbapi-queue.patch` to the pinned plugin, not to VDR core. Rebuild the
static library before relinking. See [queue tests](../../packages/rt/README.md).
Extract `out/axe-vdr-2.8.4-plugins-sh4.tar.gz` separately. Use only
`sh run-3.sh --check` and `sh run-3.sh` in the new directory. The first
command should list both static plugins. It does not test reception.
The profile defaults to local OSCam TCP 127.0.0.1:9000 and permits only
localhost through Streamdev's client ACL. To allow a trusted LAN client,
add its individual IP to the active profile's
`config-ID/plugins/streamdev-server/streamdevhosts.conf` before startup.
HTTP and VTP listen on ports 3000 and 2004; keep them off public networks.
Use a separate profile directory from the standard recorder.

## Standard package

Extract out/axe-vdr-2.8.4-sh4.tar.gz into a new directory on a trusted
NFS export so that /mnt/mnt/axe-vdr-2.8.4 is visible on the receiver.
Do not unpack over existing settings. Allow the mapped NFS user to write
to the package directory and config. Keep sufficient free recording space.
Use a normal USB boot with existing SCR settings, NOT the RAM rehearsal.
The default run.sh uses input 1 EN50494 profile 4:1175, 1:1025, 2:1075, 3:1125.
Never use these bands simultaneously on another receiver.

For input 1 with 1210/2040/1680/1420 (slots 0,3,2,1), or slots 0,1,2,3
with either 1210/1420/1680/2040 or 975/1025/1075/1125, use
`sh run-3.sh --check` in the package directory while minisatip is running.
This creates config-3, config-1210 or config-975 on first use and tests
NFS execution and write access without tuning. Skip the RAM copy below
and substitute `sh run-3.sh` for `sh run.sh` after switching to board mode.
Keep this trusted NFS export available throughout the session.

With all clients stopped, on the receiver, in a single shell:

    cd /mnt/mnt/axe-vdr-2.8.4 || exit 1
    sha256sum -c SHA256SUMS || exit 1
    cp vdr /var/run/axe-vdr && chmod 700 /var/run/axe-vdr || exit 1
    /var/run/axe-vdr --version || exit 1
    grep '^MINISATIP=' /etc/axe-active.config
    # Continue only for MINISATIP="yes".
    axe-satip stop || exit 1
    sed -i 's/^MINISATIP="yes"$/MINISATIP="no"/' /etc/axe-active.config
    axe-satip board && sh run.sh

Use a second SSH session for logread and /proc/axe_sec. SVDRP is configured
for localhost only, port 6419. Try LSTC and STAT disk. No recording starts
automatically. Stop VDR with Ctrl-C before restoring minisatip:

    axe-satip stop || exit 1
    sed -i 's/^MINISATIP="no"$/MINISATIP="yes"/' /etc/axe-active.config
    axe-satip live

Only the active RAM snapshot is changed. A reboot restores the stored
configuration. Do not reboot or unmount the export during a recording.

Each recorder uses an 8 MiB ring buffer rounded down to whole TS packets.
The SCR mutex also covers the initial 13 V request on concurrent tune-ins.
The recorder batches TS continuations in the existing ring buffer. The
frame parser, PAT boundaries and continuity checks remain enabled. Index
regeneration uses the original non-batched mode. To compare frame offsets
and error flags on synthetic video, run the build with TEST_BATCH=1
(requires ffmpeg with libx264 and qemu-sh4 on PATH).
