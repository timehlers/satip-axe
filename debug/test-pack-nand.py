"""Exercise the generated scripts only with simulated U-Boot commands."""
import gzip
import hashlib
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pack_nand import package, LAYOUT, UPDATE


def fixture(name):
    payload = gzip.compress(bytes(24) + b"\x20\x3f\x45\x53" + bytes(8192))
    header = bytearray(struct.pack(">7I4B32s", 0x27051956, 0, 0, len(payload),
                                   0x81000000, 0x81001000, zlib.crc32(payload),
                                   5, 9, 2, 1, name))
    struct.pack_into(">I", header, 4, zlib.crc32(header))
    return bytes(header) + payload


stub = """
setenv() { echo "set $*"; export "$1=$2"; }
fatload() { echo "load $*"; filesize=$SIZE; test "$FAIL" != load; }
crc32() { echo "crc $*"; test "$FAIL" != crc; }
itest() { echo "compare $*"; if test "$1" = '*84010000'; then test "$FAIL" != checksum; else test "$1" = "$3"; fi; }
iminfo() { echo "check $*"; test "$FAIL" != "$1"; }
fill() { echo "fill $*"; test "$FAIL" != pad; }
nand() {
    echo "nand $*"
    if test "$1" = read.jffs2; then
        reads=$((reads+1))
        if test "$reads" = 1; then test "$FAIL" != unreadable; return; fi
    fi
    test "$FAIL" != "$1"
}
cmp() {
    echo "cmp $*"
    if test "$reads" = 1; then test "$FAIL" = identical; else test "$FAIL" != mismatch; fi
}
saveenv() { echo "save $bootcmd"; test "$FAIL" != save; }
reset() { echo reboot; }
"""

with tempfile.TemporaryDirectory() as tmp:
    image = Path(tmp) / "satip-axe-100-nand.fw"
    image.write_bytes(fixture(b"AXE USB IDL4K test"))
    try:
        package(image)
    except ValueError as exc:
        assert "expected IDL4K NAND" in str(exc)
    else:
        raise AssertionError("accepted USB image")
    data = fixture(b"AXE NAND IDL4K test")
    image.write_bytes(data)
    package(image)
    with zipfile.ZipFile(image.with_suffix(".zip")) as archive:
        assert "idl4k.scr" not in archive.namelist()
        assert archive.read(image.name) == data
        manifest = archive.read("SHA256SUMS").decode().splitlines()
        assert len(manifest) == 3
        for line in manifest:
            digest, name = line.split()
            assert digest == hashlib.sha256(archive.read(name)).hexdigest()
        for slot in ("fw1", "fw2"):
            blob = archive.read(f"flash-{slot}.scr")
            assert struct.unpack(">II", blob[64:72]) == (len(blob)-72, 0)
            assert struct.unpack_from(">I", blob, 24)[0] == zlib.crc32(blob[64:])
            commands = blob[72:].decode()
            peer = "fw2" if slot == "fw1" else "fw1"
            target = f"run updatefw;nboot.jffs2 $load_addr {slot}-nand0"
            cmd = f"run updatefw;nboot.jffs2 $load_addr {peer}-nand0"
            commands = commands.replace("itest.l", "itest").replace("mw.b", "fill").replace("cmp.b", "cmp")
            for fail in ("none", "factory", "active", "unknown", "layout", "usb", "load", "size",
                         "crc", "checksum", "85000000", "pad", "unreadable", "identical",
                         "erase", "write.jffs2", "read.jffs2", "mismatch", "87000000", "save"):
                env = dict(PATH="/nonexistent", FAIL=fail, autostart="yes", load_addr="0x84000000",
                           updatefw=UPDATE + " " if fail != "usb" else "unknown",
                           mtdids="nand0=gen_nand.1", mtdparts=LAYOUT, bootcmd=cmd, SIZE=f"{len(data):x}")
                if fail == "active":
                    env["bootcmd"] = target
                if fail == "factory":
                    env["bootcmd"] = cmd.replace(";", "; ") + ";"
                if fail == "unknown":
                    env["bootcmd"] = "run custom"
                if fail == "layout":
                    env["mtdparts"] = "unknown"
                if fail == "size":
                    env["SIZE"] = "10"
                result = subprocess.run(["/bin/sh", "-fc", stub + commands], text=True,
                                        stdout=subprocess.PIPE, env=env, check=True).stdout
                ok = fail in ("none", "factory", "identical", "unreadable")
                assert ("reboot" in result) == ok, (fail, result)
                assert ("save " in result) == (ok or fail == "save"), (fail, result)
                assert f"{peer}-nand0" not in result
                if fail in ("active", "unknown", "layout", "usb", "load", "size", "crc",
                            "checksum", "85000000", "pad", "identical"):
                    assert "nand erase" not in result and "nand write" not in result
                if ok:
                    assert f"save {target}" in result
                    assert f"compare *84010000 == {zlib.crc32(data):08x}" in result
                    assert f"nand read.jffs2 87000000 {slot}-nand0 800" in result
                    if fail != "identical":
                        assert f"nand write.jffs2 85000000 {slot}-nand0 800" in result
print("PASS NAND archive and both flash scripts, including failure and repeat paths")
