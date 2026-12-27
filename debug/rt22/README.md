# AXE RT image build

The firmware build invokes `build-assist.sh --image` with the prepared
kernel and library source paths. It checks admission policy and verifies
the worker digest before packaging. Only the image configuration is
supported here; experimental build flags require separate lab sources.

# VDR recording checks

On the file server, after recording finishes, use
`python3 vdr-cc.py --triple /path/to/video START` with the numeric suffix
of the Triple timers or pass individual .rec directories. Segment boundaries
preserve CC state. VDR regenerates PAT/PMT; these cannot prove input continuity.
Exit 1 indicates TS errors or signalled discontinuities, 2 invalid input.
Identical repeated payload packets are counted separately.
