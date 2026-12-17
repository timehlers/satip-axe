"""Test only our own generated script; never execute arbitrary ZIP input."""
import hashlib
from pathlib import Path
import struct
import subprocess
import runpy
import zipfile
import zlib

source = Path(__file__).with_name("pack-fw1-test.py")
commands = runpy.run_path(str(source))["commands"]
with zipfile.ZipFile(source.parents[1] / "out/satip-axe-100-rc3-fw1-test.zip") as archive:
    assert archive.namelist() == ["idl4k.scr", "SHA256SUMS"]
    blob = archive.read("idl4k.scr")
    assert archive.read("SHA256SUMS") == hashlib.sha256(blob).hexdigest().encode() + b"  idl4k.scr\n"
header = struct.unpack(">7I4B32s", blob[:64])
assert header[0] == 0x27051956 and header[7:11] == (5, 7, 6, 0)
assert header[1] == zlib.crc32(blob[:4] + bytes(4) + blob[8:64])
assert header[3] == len(blob)-64 and header[6] == zlib.crc32(blob[64:])
assert struct.unpack(">II", blob[64:72]) == (len(blob)-72, 0)
assert blob[72:] == commands
commands = commands.decode("ascii")
assert "saveenv" not in commands and "nand " not in commands
stub = """
setenv() { echo "$*"; }
load() { echo "load $*"; return "$LOAD_RC"; }
iminfo() { echo "check $*"; return "$CRC_RC"; }
bootm() { echo "boot $*"; }
"""
for load, crc in [(1, 0), (0, 1), (0, 0)]:
    result = subprocess.check_output(["/bin/sh", "-c", stub + commands.replace("nboot.jffs2", "load")],
                                     text=True, env={"PATH": "/nonexistent", "LOAD_RC": str(load),
                                                     "CRC_RC": str(crc)})
    expected = ["AXE FW1 test", "autostart no", "verify yes", "load 85000000 fw1-nand0"]
    if not load:
        expected.append("check 85000000")
        if not crc:
            expected.extend(["bootargs axe.bootwdt=1", "boot 85000000"])
    assert result.splitlines() == expected + ["autostart yes", "AXE FW1 test returned"]
print("PASS FW1 ZIP, checksums, load failure, CRC failure and boot command")
