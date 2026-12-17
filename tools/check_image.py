"""Check the legacy AXE RAM image format, not whether the code will boot."""

import argparse
import gzip
import struct
import zlib
from pathlib import Path


USB_MARKER = b"0000001100000000etc/axe-usb-test\0"


def check(path, *, usb=False):
    with path.open("rb") as stream:
        header = stream.read(64)
        magic, hcrc, _, size, load, entry, dcrc, os, arch, kind, comp, name = (
            struct.unpack(">7I4B32s", header)
        )
        if magic != 0x27051956 or (os, arch, kind, comp) != (5, 9, 2, 1):
            raise ValueError("expected legacy Linux/SuperH gzip kernel uImage")
        if zlib.crc32(header[:4] + bytes(4) + header[8:]) != hcrc:
            raise ValueError("header CRC mismatch")
        if usb and not name.startswith(b"AXE USB IDL4K "):
            raise ValueError("expected AXE USB image, not NAND firmware")
        if (load, entry) != (0x81000000, 0x81001000):
            raise ValueError(f"unexpected load={load:#x} entry={entry:#x}")
        if path.stat().st_size != size + 64:
            raise ValueError("unexpected payload length")
        crc = 0
        while chunk := stream.read(65536):
            crc = zlib.crc32(chunk, crc)
        if crc != dcrc:
            raise ValueError("payload CRC mismatch")
        stream.seek(64)
        with gzip.GzipFile(fileobj=stream) as image:
            first = image.read(4096)
            if first[24:28] != struct.pack("<I", 0x53453F20):
                raise ValueError("missing little-endian SH 32-bit boot marker")
            length = len(first)
            found = USB_MARKER in first
            tail = first[-len(USB_MARKER):]
            while chunk := image.read(65536):
                length += len(chunk)
                if usb and length >= 0x84000000 - load:
                    raise ValueError("raw image overlaps USB script")
                if usb and not found:
                    found = USB_MARKER in tail + chunk
                    tail = chunk[-len(USB_MARKER):]
                if length > 0x1F000000 - 0x01000000:
                    raise ValueError("exceeds configured AXE RAM range")
            if usb and not found:
                raise ValueError("missing USB initramfs marker")
            if length < entry - load + 2:
                raise ValueError("no instruction at entry")
    print(name.rstrip(bytes(1)).decode("ascii", "replace"))
    print(f"load={load:#x} entry={entry:#x} end_exclusive={load+length:#x}")
    print(f"gzip={size} raw={length} CRCs OK, SH32 marker OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    try:
        check(parser.parse_args().image)
    except (OSError, EOFError, ValueError, struct.error, zlib.error) as error:
        parser.exit(1, f"{error}\n")
