"""Host-only image validation. Never invoke write or open an MTD device."""
import gzip
import hashlib
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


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
