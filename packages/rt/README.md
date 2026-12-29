# AXE libdvbcsa queue (hardware validation pending)

The static MR18 UINT32 library adds `<dvbcsa/dvbcsa_queue.h>`. Existing
`dvbcsa_bs_decrypt` callers remain synchronous. This is an AXE extension,
not an upstream ABI. It changes dispatch, not the cipher or RT firmware.

* One serialized queue per owner, four outstanding single-batch tickets
  at most. The driver still enforces its own admission limit. No helper
  thread. The RT device is exclusive to one process at a time.
* Set the key under the caller's lock. Each ticket keeps an independent
  snapshot. Submit either up to 32 terminated descriptors or a counted
  range. Descriptors may be reused, but the original, disjoint payloads
  must remain valid and untouched through flush. Flush before cancellation
  or teardown. Do not fork with an active session.
* A full queue probes each ticket once and waits for the oldest if none
  is ready. On EBUSY with pending work, retire one and retry once. If
  still busy, finish locally. Missing device or failed collection uses
  the host implementation on the original input. ENOTTY or ID exhaustion
  uses synchronous CALL first. There is no continuous polling.
* Flush completes the whole window and clears the selected key. Output
  is consumed in original order only after flush. No cross-call buffering.

The VDR dvbapi patch groups up to 96 **already available** payloads of
one key index, split by parity. It does not wait for 96 packets. The
adapter flushes before returning. On queue allocation failure it uses
the old API in chunks of at most 32. VDR without plugins is unchanged.
The normal minisatip build uses a per-thread queue for more than 32
payloads. The separate rt-minisatip target is not the firmware build.

## Verification

From the project root, with the usual toolchain and VDR dependencies:

    make out/pkg/libdvbcsa.done out/pkg/minisatip.done
    SANITIZE=1 sh debug/test-rt-queue.sh
    sh debug/test-rt-service.sh
    VDR_POOL=yes PLUGINS=1 sh tools/build-vdr.sh
    sh debug/test-queue-mini.sh "$(cat out/pkg/minisatip.source)"
    sh debug/rt22/check-vdr.sh out/vdr-sh4/2.8.4

The native test compares against the host implementation with simulated
device replies. It does not exercise the kernel or SH4. The image build
enables the single-ticket subset in debug/rt22.

Test VDR and minisatip separately. Check ticket_last deltas during actual
reception, parity/key transitions, retunes, stop and restart. Compare four
streams at comparable input rates. Keep measuring after a latency breach:
any PCR lag >= 1 s misses the live target, even without CC gaps, resets
or DVR overruns. A functional queue check is not a live performance pass.
