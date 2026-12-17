"""Print only boot settings from a validated IDL4K SPI backup."""
from pathlib import Path
import sys
import zlib

data = Path(sys.argv[1]).read_bytes()
if len(data) != 0x200000:
    sys.exit("Unexpected SPI size")
env = data[0x80000:0x84000]
if zlib.crc32(env[4:]) != int.from_bytes(env[:4], "little"):
    sys.exit("SPI environment CRC mismatch; boot selection unknown")
body, end, _ = env[4:].partition(b"\0\0")
if not end:
    sys.exit("Unterminated SPI environment")
keys = (b"bootcmd", b"updatefw", b"load_addr", b"mtdparts", b"satip-axe")
settings = {}
for entry in body.split(b"\0"):
    key, sep, value = entry.partition(b"=")
    if key in keys:
        if not sep or key in settings or not value.isascii() or not value.decode().isprintable():
            sys.exit("Ambiguous SPI boot settings")
        settings[key] = value
print("SPI environment 0x80000 CRC OK")
for key in keys:
    print(key.decode(), settings.get(key, b"<missing>").decode(), sep="=")
if not all(settings.get(key) for key in keys[:-1]):
    sys.exit("Incomplete boot settings; do not infer slot")
