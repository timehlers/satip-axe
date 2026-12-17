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


def lookup(read, ino):
    mounted = any(line.split()[1:3] == [b"/mnt/data", b"jffs2"]
                  and line.split()[0] in (b"/dev/mtdblock4", b"mtd:nand-data")
                  for line in read("cat /proc/mounts").splitlines())
    if not mounted:
        return " lookup=not-mounted"
    try:
        paths = read(f"find /mnt/data -xdev -inum {ino} -print0")
    except (subprocess.SubprocessError, OSError):
        return " lookup=unavailable"
    names = [ascii(p.decode("utf-8", "surrogateescape"))
             for p in paths.split(b"\0") if p]
    return " current-paths=" + (", ".join(names) or "none")


def describe(data, offset, read=None):
    if len(data) != 2 * PAGE:
        raise ValueError("short or contaminated SSH read")
    node = data[offset % PAGE:]
    following = data[PAGE:]
    state = "all-ff" if following == b"\xff" * PAGE else header(following)
    status = header(node)
    left = PAGE - offset % PAGE
    if status == "valid-header-e002":
        stored, = struct.unpack_from("<I", node, 64)
        valid = stored == crc(node[:60])
        status += " inode-crc=" + ("ok" if valid else "bad")
        if valid:
            length, = struct.unpack_from("<I", node, 4)
            pos, size, unpacked = struct.unpack_from("<III", node, 44)
            expected, = struct.unpack_from("<I", node, 60)
            end = 68 + size
            status += f" file-offset={pos} csize={size} dsize={unpacked}"
            if length != end:
                status += " data-crc=invalid-length"
            else:
                status += f" beyond-page={max(0, end - left)}"
                if end > len(node):
                    status += " data-crc=outside-sample"
                else:
                    actual = crc(node[68:end])
                    status += " data-crc=" + ("ok" if actual == expected else "bad")
                    status += f" stored={expected:08x} calculated={actual:08x}"
        # Header CRC covers only the first eight bytes. Never interpret
        # bytes from the next page as part of a truncated inode prefix.
        if left >= 16:
            ino, = struct.unpack_from("<I", node, 12)
            status += f" ino={ino}"
            if left >= 20:
                version, = struct.unpack_from("<I", node, 16)
                status += f" version={version}"
            if read and 0 < ino < 0xffffffff:
                status += lookup(read, ino)
    return f"offset=0x{offset:08x} bytes-to-boundary={left} node={status} next={state}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--paths", action="store_true",
                        help="show current path candidates (may reveal private names)")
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
        print(describe(read(cmd), offset, read if args.paths else None), flush=True)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        raise SystemExit(f"Read failed: {error}")
