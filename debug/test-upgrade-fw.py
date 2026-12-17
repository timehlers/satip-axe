"""Host-only image validation. Never invoke write or open an MTD device."""
import gzip
import hashlib
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from check_image import USB_MARKER
from pack_usb_boot import build


def image(name, payload):
    header = bytearray(struct.pack(
        ">7I4B32s", 0x27051956, 0, 0, len(payload), 0x81000000, 0x81001000,
        zlib.crc32(payload), 5, 9, 2, 1, name))
    struct.pack_into(">I", header, 4, zlib.crc32(header))
    return header + payload


with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp) / "fixture.fw"
    payload = gzip.compress(bytes(24) + b"\x20\x3f\x45\x53" + bytes(8192))
    name = b"AXE NAND IDL4K test"
    valid = image(name, payload)
    for data, accepted, bad_hash in [
        (valid, True, False), (valid, False, True),
        (image(b"AXE USB IDL4K test", payload), False, False),
        (image(name, payload[:-2]), False, False),
        (image(name, payload + b"x"), False, False),
        (image(name, gzip.compress(bytes(8192))), False, False),
        (valid[:-1] + b"x", False, False),
    ]:
        path.write_bytes(data)
        digest = "0"*64 if bad_hash else hashlib.sha256(data).hexdigest()
        result = subprocess.run([sys.argv[1], "image", path, digest], capture_output=True)
        assert result.returncode == (0 if accepted else 1), result
    print("PASS image validation: SHA256, USB rejection, CRC, gzip, SH32")

    path = Path(tmp) / "satip-axe-100-rc2-usb.fw"
    usb = b"AXE USB IDL4K test"
    # Split the newc marker across two decompressor reads.
    raw = gzip.decompress(payload)
    marked = gzip.compress(raw.ljust(4096 + 65536 - 5, b"\0") + USB_MARKER)
    for data, reason in [(valid, "expected AXE USB image"),
                         (image(usb, payload), "missing USB initramfs marker")]:
        path.write_bytes(data)
        try:
            build(path)
        except ValueError as exc:
            assert reason in str(exc), exc
        else:
            raise AssertionError("accepted wrong USB boot image")
    path.write_bytes(image(usb, marked))
    script = build(path)
    assert b"fatload usb 0:1 85000000 satip-axe-100-rc2-usb.fw" in script
    print("PASS USB script: NAND rejection, initramfs marker and fatload filename")
