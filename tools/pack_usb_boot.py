"""Build a legacy IDL4K autoscr image for RAM boot, never flash."""
import argparse
from pathlib import Path
import re
import struct
import zlib

from check_image import check


def build(image):
    if not re.fullmatch(r"satip-axe-[0-9]+(?:-rc[0-9]+)?-usb(?:-diag|"
                        r"(?:-wdt)?(?:-firstboot)?(?:-personal)?)\.fw", image.name):
        raise ValueError("expected satip-axe-VERSION-usb.fw")
    if image.stat().st_size > 32 * 1024 * 1024:
        raise ValueError("image exceeds test staging area")
    check(image, usb=True)
    # U-Boot loads idl4k.scr at 84000000. Keep the script intact.
    commands = f"""setenv silent
setenv autostart no
setenv verify yes
setenv bootargs axe.bootwdt=1
if fatload usb 0:1 85000000 {image.name}; then
    if iminfo 85000000; then
        bootm 85000000
    fi
fi
echo AXE USB boot failed
""".encode("ascii")
    return autoscr(commands, b"AXE USB RAM boot")


def autoscr(commands, title):
    payload = struct.pack(">II", len(commands), 0) + commands
    # Match the script type and architecture tag of the original idl4k.scr.
    header = bytearray(struct.pack(">7I4B32s", 0x27051956, 0, 0, len(payload),
                                   0, 0, zlib.crc32(payload), 5, 7, 6, 0,
                                   title))
    struct.pack_into(">I", header, 4, zlib.crc32(header))
    return header + payload


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    args = parser.parse_args()
    args.image.with_name("idl4k.scr").write_bytes(build(args.image))
