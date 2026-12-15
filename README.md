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

The DVB module requires a private copy of the XP70 firmware from your own
IDL4K 1.25.0.157 installation. The extractor checks the module hash and
section descriptors before writing any payload.

```sh
export STAPI=/absolute/path/to/stapi_core_stripped.ko
make -j4 kernel
```

Kernel and in-tree modules are under `out/build/`; the external FLEX and
watchdog modules are under `out/modules/`. Keep generated firmware headers,
modules containing the payload and images private. Do not commit `out/`.
