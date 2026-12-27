# VDR recording checks

On the file server, after recording finishes, use
`python3 vdr-cc.py --triple /path/to/video START` with the numeric suffix
of the Triple timers or pass individual .rec directories. Segment boundaries
preserve CC state. VDR regenerates PAT/PMT; these cannot prove input continuity.
Exit 1 indicates TS errors or signalled discontinuities, 2 invalid input.
Identical repeated payload packets are counted separately.
