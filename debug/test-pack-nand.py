"""Exercise the generated scripts only with simulated U-Boot commands."""
import gzip
import hashlib
from itertools import product
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from pack_nand import package, flash_commands, detect_slot, LAYOUT


def fixture(name):
    payload = gzip.compress(bytes(24) + b"\x20\x3f\x45\x53" + bytes(8192))
    header = bytearray(struct.pack(">7I4B32s", 0x27051956, 0, 0, len(payload),
                                   0x81000000, 0x81001000, zlib.crc32(payload),
                                   5, 9, 2, 1, name))
    struct.pack_into(">I", header, 4, zlib.crc32(header))
    return bytes(header) + payload


stub = """
printenv() { test "$1" = updatefw && test -n "$updatefw"; }
setenv() { if test "$1" != axephase; then echo "set $*"; fi; export "$1=$2"; }
fatload() { echo "load $*"; filesize=$SIZE; test "$FAIL" != load; }
crc32() { echo "crc $*"; test "$FAIL" != crc; }
itest() { echo "compare $*"; if test "$1" = '*84010000'; then test "$FAIL" != checksum; else test "$1" = "$3"; fi; }
iminfo() { echo "check $*"; test "$FAIL" != "$1"; }
fill() { echo "fill $*"; test "$FAIL" != pad; }
nand() {
    echo "nand $*"
    if test "$1" = read.jffs2; then
        reads=$((reads+1))
        if test "$reads" = "$PRE"; then test "$FAIL" != unreadable; return; fi
    fi
    test "$FAIL" != "$1"
}
cmp() {
    echo "cmp $*"
    if test "$reads" = "$PRE"; then test "$FAIL" = identical; else test "$FAIL" != mismatch; fi
}
saveenv() { echo "save $bootcmd"; test "$FAIL" != save; }
reset() { echo reboot; }
bootm() { echo "boot $*"; }
"""

for command in ("", "fw1-nand0", "run updatefw;nboot.jffs2 $load_addr fw1-nand0 fw2-nand0",
                "run updatefw;nboot.jffs2 $load_addr fw2-nand0 extra",
                "run custom;nboot.jffs2 $load_addr fw2-nand0",
                "run updatefw;nboot.jffs2 0x84000000 fw1-nand0"):
    script = stub + "\n".join(detect_slot()) + '\necho "$axephase"'
    phase = subprocess.check_output(["/bin/sh", "-fc", script], text=True,
                                    env={"bootcmd": command}).splitlines()[-1]
    assert phase not in ("fw1", "fw2"), (command, phase)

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
    probe = "\n".join(flash_commands("fw1", image.name, data, "preflight"))
    assert "preflight PASS" in probe
    assert not any(token in probe for token in ("nand ", "saveenv", "setenv bootcmd", "bootm ", "reset"))
    with zipfile.ZipFile(image.with_suffix(".zip")) as archive:
        assert "idl4k.scr" not in archive.namelist()
        assert archive.read(image.name) == data
        manifest = archive.read("SHA256SUMS").decode().splitlines()
        assert len(manifest) == 8
        for line in manifest:
            digest, name = line.split()
            assert digest == hashlib.sha256(archive.read(name)).hexdigest()
        for slot, mode in product(("fw1", "fw2"), ("always", "inactive", "rotate", "activate")):
            protected = mode == "inactive"
            prefix = "flash-inactive" if protected else "flash"
            if mode == "activate":
                prefix = "only-activate"
            blob = archive.read("flash-rotate.scr" if mode == "rotate" else f"{prefix}-{slot}.scr")
            assert struct.unpack(">II", blob[64:72]) == (len(blob)-72, 0)
            assert struct.unpack_from(">I", blob, 24)[0] == zlib.crc32(blob[64:])
            commands = blob[72:].decode()
            assert "if printenv updatefw; then" in commands and "$updatefw" not in commands
            assert "87000000" not in commands and 'test "$bootcmd"' not in commands
            peer = "fw2" if slot == "fw1" else "fw1"
            target = f"run updatefw;nboot.jffs2 $load_addr {slot}-nand0"
            cmd = f"run updatefw;nboot.jffs2 $load_addr {peer}-nand0"
            commands = commands.replace("itest.l", "itest").replace("mw.b", "fill").replace("cmp.b", "cmp")
            for fail in ("none", "factory", "active", "active_factory", "unknown", "layout", "usb", "load", "size",
                         "crc", "checksum", "85000000", "pad", "unreadable", "identical",
                         "erase", "write.jffs2", "read.jffs2", "mismatch", "82000000", "save"):
                env = dict(PATH="/nonexistent", FAIL=fail, autostart="yes", load_addr="0x84000000",
                           PRE=str(int(protected)), updatefw='if test "${filesize}" != ""; then autoscr $load_addr; fi ',
                           mtdids="nand0=gen_nand.1", mtdparts=LAYOUT, bootcmd=cmd, SIZE=f"{len(data):x}")
                active = fail in ("active", "active_factory")
                if fail == "usb":
                    del env["updatefw"]
                if mode == "rotate" and active:
                    # The other slot iteration exercises this initial default.
                    continue
                if active:
                    env["bootcmd"] = target
                if fail in ("factory", "active_factory"):
                    env["bootcmd"] = env["bootcmd"].replace(";", "; ") + ";"
                if fail == "unknown":
                    env["bootcmd"] = "run custom"
                if fail == "layout":
                    env["mtdparts"] = "unknown"
                if fail == "size":
                    env["SIZE"] = "10"
                result = subprocess.run(["/bin/sh", "-fc", stub + commands], text=True,
                                        stdout=subprocess.PIPE, env=env, check=True).stdout
                if mode == "activate":
                    assert not any(token in commands for token in ("nand erase", "nand write", "fatload", "bootm"))
                    ok = fail not in ("unknown", "layout", "usb", "pad", "read.jffs2",
                                      "crc", "checksum", "82000000", "save") and not active
                    assert result.count("reboot") == int(ok)
                    assert result.count("save ") == int(ok or fail == "save")
                    if active or fail == "unknown":
                        assert "set bootcmd" not in result and "nand " not in result
                    if ok:
                        assert f"nand read.jffs2 82000000 {slot}-nand0 800" in result
                        assert result.index(f"compare *84010000 == {zlib.crc32(data):08x}") < result.index("check 82000000")
                        assert result.index("check 82000000") < result.index(f"save {target}")
                    continue
                ok = fail in ("none", "factory", "identical", "unreadable")
                ok = ok or (active and not protected)
                assert ("reboot" in result) == (ok and protected), (fail, result)
                assert ("boot 85000000" in result) == (ok and not protected), (fail, result)
                assert ("save " in result) == ((ok and not active) or fail == "save"), (fail, result)
                if active:
                    assert "set bootcmd" not in result
                assert f"{peer}-nand0" not in result
                skip = protected and (active or fail == "identical")
                if skip or fail in ("unknown", "layout", "usb", "load", "size", "crc",
                                    "checksum", "85000000", "pad"):
                    assert "nand erase" not in result and "nand write" not in result
                if ok:
                    assert result.count("save ") == int(not active)
                    assert result.count("boot 85000000") == int(not protected)
                    if not active:
                        assert result.index("check 82000000") < result.index(f"save {target}")
                    assert f"compare *84010000 == {zlib.crc32(data):08x}" in result
                    assert f"nand read.jffs2 82000000 {slot}-nand0 800" in result
                    if not skip:
                        assert result.count(f"nand erase {slot}-nand0") == 1
                        assert f"nand write.jffs2 85000000 {slot}-nand0 800" in result
                    if mode == "rotate" and fail == "none":
                        env["bootcmd"] = next(line[5:] for line in result.splitlines()
                                              if line.startswith("save "))
                        again = subprocess.check_output(["/bin/sh", "-fc", stub + commands],
                                                        text=True, env=env)
                        assert again.count("nand erase ") == 1
                        assert f"nand erase {peer}-nand0" in again
                        assert f"save {cmd}" in again and "reboot" not in again
print("PASS NAND archive, five flash scripts and two activation-only scripts")
