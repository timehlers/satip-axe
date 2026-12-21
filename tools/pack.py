"""Wrap an IDL4K kernel and initramfs in a legacy gzip uImage."""

import argparse
import gzip
import struct
import zlib
from pathlib import Path

from check_image import USB_MARKER, check
from axe_version import version


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--target", choices=("usb", "release"), required=True)
    args = parser.parse_args()
    raw = args.image.read_bytes()
    if len(raw) >= 0x84000000 - 0x81000000:
        parser.error("raw image overlaps USB staging address")
    for marker in (b"AXE STAGE $stage: /init running", b"AXE STx7108: CPU idle polling",
                   b"idl4k-nim.ko\0", b"stv0900.ko\0", b"sbin/minisatip\0",
                   b"usr/share/minisatip/html/status.html\0", b"oscamd\0"):
        if marker not in raw:
            parser.error(f"missing image marker: {marker!r}")
    # Match the newc entry, not a path string embedded in upgrade-fw.
    if (USB_MARKER in raw) != (args.target == "usb"):
        parser.error("USB marker does not match target")
    medium = "NAND" if args.target == "release" else "USB"
    name = f"AXE {medium} IDL4K 6.12.122 {version}".encode("ascii")
    if len(name) > 32:
        parser.error("VERSION exceeds uImage header capacity")
    payload = gzip.compress(raw, compresslevel=9, mtime=0)
    header = bytearray(struct.pack(
        ">7I4B32s", 0x27051956, 0, 0, len(payload), 0x81000000, 0x81001000,
        zlib.crc32(payload), 5, 9, 2, 1, name,
    ))
    struct.pack_into(">I", header, 4, zlib.crc32(header))
    if len(payload) + 64 > 32 * 1024 * 1024:
        parser.error("image exceeds firmware partition")
    args.output.write_bytes(header + payload)
    check(args.output)


if __name__ == "__main__":
    main()
