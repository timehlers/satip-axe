# satip-axe

Linux 6.12 development branch for the STx7108-based IDL4K SAT>IP receivers.
The previous firmware and its build instructions are preserved on
`legacy-2.6`. See [published releases](https://github.com/timehlers/satip-axe/releases)
for existing firmware.

This branch currently builds the kernel and modules, **not a flashable
firmware image**. The userspace, initramfs and release packaging migration
is still in progress. Do not use the legacy flash scripts with this build.

## Kernel build

Use a Linux host with GNU make, GCC, binutils, flex, bison, bc, Perl,
Python 3, patch, tar, xz, sha256sum, curl and the OpenSSL/libelf development
headers. The reference cross compiler is Bootlin sh-sh4--musl--stable-2025.08-1.

```sh
export PATH=/path/to/sh-sh4--musl--stable-2025.08-1/bin:$PATH
make kernel-config
```

This downloads Linux 6.12.121, verifies the archive, applies the patches in
`kernel/series` and creates `out/build/.config`. To use a local archive,
set `LINUX_ARCHIVE` to its absolute path. Start with a fresh `out/`
directory after changing patches or after an interrupted extraction.

The kernel build automatically extracts the XP70 transport processor firmware
from the original `firmware/idl4k-1.25.0.157.bin` carried over from
`legacy-2.6`. No separate STAPI installation is needed. The extractor checks
the image and embedded module SHA-256 hashes and all five section descriptors.
Run `python3 tools/verify-tp2.py` to print the section hashes independently.
The vendor image is a firmware source only; its Linux drivers are not installed.

```sh
make -j4 kernel
```

Kernel and in-tree modules are under `out/build/`; the external FLEX and
watchdog modules are under `out/modules/`. Do not commit `out/`.
Check redistribution rights for the vendor image and derived firmware
before publishing a release.
