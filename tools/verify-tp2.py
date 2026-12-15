#!/usr/bin/env python3
"""Verify the IDL4K 1.25.0.157 XP70 sections without touching hardware."""

import argparse
import gzip
import hashlib
import struct
from pathlib import Path


IMAGE = Path(__file__).resolve().parents[1] / "firmware/idl4k-1.25.0.157.bin"
IMAGE_SHA256 = "cabfe6ef1519849eca5e83d0c8e33f06960f4d633ef6e38837eb554e1106d137"
MODULE_NAME = b"root/modules_idl4k_7108_ST40HOST_LINUX_32BITS/stapi_core_stripped.ko\0"
MODULE_SHA256 = "6023415f02230f3d6aec03350c028d92d04cb7117ca64b4e1e191c4fb07e9e80"
RODATA = 0x5ED98
TP2_TABLE = 0x13A00
SECTIONS = (
    (".startup", 0x400000, 32, 0x10000),
    (".thandlers", 0x400040, 156, 0x10040),
    (".text", 0x4000DC, 35220, 0x100DC),
    (".rodata", 0x408A70, 1284, 0x18A70),
    (".data", 0x4490, 16, 0x4490),
)


def extract_module(image):
    if hashlib.sha256(image).hexdigest() != IMAGE_SHA256:
        raise ValueError("expected original IDL4K 1.25.0.157 uImage (SHA256 mismatch)")
    # The pinned uImage holds a gzip kernel with an uncompressed newc initramfs.
    kernel = gzip.decompress(image[64:])
    start = kernel.index(MODULE_NAME) - 110
    header = kernel[start:start + 110]
    if header[:6] != b"070701" or int(header[94:102], 16) != len(MODULE_NAME):
        raise ValueError("invalid STAPI newc entry")
    size = int(header[54:62], 16)
    offset = start + ((110 + len(MODULE_NAME) + 3) & ~3)
    return kernel[offset:offset + size]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--header", action="store_true", help="emit the XP70 C header")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--image", type=Path, default=IMAGE)
    source.add_argument("module", type=Path, nargs="?", help="verify an extracted module instead")
    args = parser.parse_args()
    try:
        data = args.module.read_bytes() if args.module else extract_module(args.image.read_bytes())
    except (OSError, ValueError) as error:
        parser.error(str(error))
    if hashlib.sha256(data).hexdigest() != MODULE_SHA256:
        parser.error("module hash mismatch; offsets apply only to 1.25.0.157")

    verified = []
    for index, (name, xp70, size, offset) in enumerate(SECTIONS):
        _, address, length, source = struct.unpack_from(
            "<4I", data, RODATA + TP2_TABLE + 16 * index
        )
        payload = data[RODATA + source : RODATA + source + length]
        if (address, length, len(payload)) != (xp70, size, size):
            parser.error(f"unexpected descriptor for {name}")
        if name == ".rodata" and b"08:28:05 Mar 12 2013" not in payload:
            parser.error("unexpected firmware build")
        verified.append((name, offset, payload))

    if args.header:
        for index, (_, _, payload) in enumerate(verified):
            words = [value for (value,) in struct.iter_unpack("<I", payload)]
            print(f"static const u32 tp2_section_{index}[] = {{")
            for start in range(0, len(words), 8):
                print("\t" + ", ".join(f"0x{w:08x}" for w in words[start:start+8]) + ",")
            print("};")
        print("static const struct tp2_section tp2_sections[] = {")
        for index, (_, offset, _) in enumerate(verified):
            name = f"tp2_section_{index}"
            print(f"\t{{ 0x{offset:05x}, {name}, ARRAY_SIZE({name}) }},")
        print("};")
    else:
        for name, offset, payload in verified:
            print(f"{name:10} 0x{0xfd600000 + offset:08x} {len(payload):5} "
                  f"{hashlib.sha256(payload).hexdigest()}")


if __name__ == "__main__":
    main()
