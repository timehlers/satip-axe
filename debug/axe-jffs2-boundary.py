"""Classify NAND page boundaries via SSH without saving or printing file data."""
import argparse
import struct
import subprocess
import zlib

PAGE = 2048


def crc(data):
    # Linux crc32(0, ...) omits the usual initial and final complements.
    return zlib.crc32(data, 0xffffffff) ^ 0xffffffff


def header(data):
    magic, kind, length, stored = struct.unpack_from("<HHII", data)
    if magic != 0x1985:
        return "no-header"
    expected = crc(struct.pack("<HHI", magic, kind | 0x2000, length))
    if stored != expected or not 12 <= length <= 131072:
        return "invalid-header"
    return f"valid-header-{kind:04x}"


def describe(data, offset):
    if len(data) != 2 * PAGE:
        raise ValueError("short or contaminated SSH read")
    node = data[offset % PAGE:]
    following = data[PAGE:]
    state = "all-ff" if following == b"\xff" * PAGE else header(following)
    status = header(node)
    if status == "valid-header-e002":
        stored, = struct.unpack_from("<I", node, 64)
        status += " inode-crc=" + ("ok" if stored == crc(node[:60]) else "bad")
    left = PAGE - offset % PAGE
    return f"offset=0x{offset:08x} bytes-to-boundary={left} node={status} next={state}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    parser.add_argument("offsets", nargs="+", type=lambda s: int(s, 16),
                        help="partition-relative hexadecimal JFFS2 node offsets")
    args = parser.parse_args()

    def read(command):
        return subprocess.run(["ssh", "-nT", "-oBatchMode=yes", "-oConnectTimeout=5",
                               "--", "root@" + args.host, command],
                              stdout=subprocess.PIPE, check=True, timeout=20).stdout

    rows = [line.split() for line in read("cat /proc/mtd").splitlines()
            if line.startswith(b"mtd4:")]
    if (len(rows) != 1 or rows[0][2:] != [b"00020000", b'"nand-data"']
            or rows[0][1] not in (b"03be0000", b"03b60000")):
        parser.error("unexpected nand-data layout")
    for offset in args.offsets:
        page = offset // PAGE
        if (offset < 0 or offset % 4 or (page + 2) * PAGE > 0x3b60000
                or page % 64 == 63):
            parser.error("need aligned offset and two pages within one data block")
        # dd opens its input read-only even on old firmware without mtd4ro.
        cmd = ("dev=/dev/mtd4ro; [ -c $dev ] || dev=/dev/mtd4; "
               f"[ -c $dev ] && dd if=$dev bs={PAGE} skip={page} count=2 2>/dev/null")
        print(describe(read(cmd), offset), flush=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        raise SystemExit(f"Read failed: {error}")
