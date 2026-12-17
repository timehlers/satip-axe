"""Host-side snapshot of the five RC100 NAND partitions, not SPI/OOB/BBT."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tarfile
import tempfile
import zlib

PARTS = {"env": 0x20000, "system": 0x400000, "fw1": 0x2000000,
         "fw2": 0x2000000, "data": 0x3b60000}

REMOTE = r"""
set -eu
exec 7>/var/run/axe-nand.lock
flock -n 7 || { echo 'NAND busy' >&2; exit 1; }
grep -qx 100 /etc/axe-usb-test
grep -Eqx '100-rc[123]-21504' /sys/module/idl4k_nim/version
grep -q ' commanded=0 lock=0 ' /proc/axe_sec
grep -q '^[01] 0 0 ' /proc/axe_live
readonly_data() {
    awk '$5=="/mnt/data" {n++; if ($3=="31:4" && $6~/^ro,/ &&
         $0~/ - jffs2 mtd:nand-data ro,/) ok=1}
         $5~/^\/mnt\/data\// {nested=1}
         END {exit !(n==1 && ok && !nested)}' /proc/self/mountinfo
}
readonly_data || { echo 'Need read-only /mnt/data without submounts' >&2; exit 1; }
for pass in 1 2; do
    for i in 0 1 2 3 4; do
        p=/sys/class/mtd/mtd$i
        dev=/dev/mtd${i}ro
        test -c "$dev"
        name=$(cat "$p/name")
        size=$(cat "$p/size")
        bad=$(cat "$p/bad_blocks")
        echo "$pass $i $name $size $bad"
        before=$(cat "$p/ecc_failures")
        cat "$dev"
        after=$(cat "$p/ecc_failures")
        corrected=$(cat "$p/corrected_bits")
        echo "ecc $before $after $corrected"
    done
done
readonly_data
cd /mnt/data
tar cf - .
readonly_data
"""


def firmware(path):
    with path.open("rb") as f:
        header = bytearray(f.read(64))
        magic, hcrc, _, length, _, _, dcrc = struct.unpack_from(">7I", header)
        header[4:8] = bytes(4)
        if (magic != 0x27051956 or zlib.crc32(header) != hcrc or
                not 0 < length <= path.stat().st_size - 64):
            return "invalid-header"
        if zlib.crc32(f.read(length)) != dcrc:
            return "bad-payload"
        return "CRCs-OK"


def snapshot(stream, out):
    unsafe = set()
    sums = {}
    with (out / "reads.txt").open("x") as log:
        for attempt in (1, 2):
            for i, (name, size) in enumerate(PARTS.items()):
                header = stream.readline(256)
                if header != f"{attempt} {i} nand-{name} {size} 0\n".encode():
                    raise ValueError(f"Unexpected layout, bad block or interrupted read at mtd{i}")
                file = out / f"{name}.{attempt}.bin"
                digest = hashlib.sha256()
                with file.open("xb") as f:
                    left = size
                    while left:
                        chunk = stream.read(min(left, 131072))
                        if not chunk:
                            raise ValueError(f"Short read: {file.name}")
                        f.write(chunk)
                        digest.update(chunk)
                        left -= len(chunk)
                tag, start, end, corrected = stream.readline(256).split()
                if tag != b"ecc" or int(start) > int(end):
                    raise ValueError("Invalid ECC sample")
                crc = firmware(file) if name.startswith("fw") else "-"
                sha = digest.hexdigest()
                same = sums.setdefault(name, sha) == sha
                if not same or int(end) != int(start) or crc not in ("-", "CRCs-OK"):
                    unsafe.add(name)
                row = (f"{file.name} ecc_failures_delta={int(end)-int(start)} "
                       f"corrected_total={int(corrected)} {crc} "
                       f"comparison={'baseline' if attempt == 1 else 'same' if same else 'DIFFERENT'}")
                print(row, flush=True)
                print(row, sha, file=log, flush=True)
    with (out / "files.tar").open("xb") as f:
        shutil.copyfileobj(stream, f)
    return unsafe, sums


def finish(out, unsafe, sums):
    archive = out / "files.tar"
    with tarfile.open(archive, "r:") as tar:
        configs = ("./satip-axe/sysconfig/config", "satip-axe/sysconfig/config")
        if not any(m.isfile() and m.size and m.name in configs for m in tar.getmembers()):
            raise ValueError("Missing NAND configuration in archive")
    for name in sorted(unsafe):
        for file in out.glob(name + ".*.bin"):
            file.rename(file.with_suffix(".UNVERIFIED.bin"))
    with (out / "SHA256SUMS").open("x") as manifest:
        for file in sorted(out.iterdir()):
            if file.name == "SHA256SUMS":
                continue
            h = hashlib.sha256()
            with file.open("rb") as f:
                for chunk in iter(lambda: f.read(131072), b""):
                    h.update(chunk)
            name = file.name.split(".")[0]
            if name in sums and name not in unsafe and h.hexdigest() != sums[name]:
                raise ValueError(f"Local checksum mismatch: {file.name}")
            print(h.hexdigest(), " " + file.name, file=manifest)
    subprocess.run(["sha256sum", "-c", "SHA256SUMS"], cwd=out, check=True)
    if unsafe:
        raise SystemExit("PARTIAL: unverified partitions: " + ", ".join(sorted(unsafe)) +
                         ". Evidence only. No repair or flash.")
    print("Matching NAND reads and firmware CRCs. Restore not tested.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    args = parser.parse_args()
    os.umask(0o077)
    if shutil.disk_usage(Path.home()).free < 512 * 1024**2:
        raise SystemExit("Need 512 MiB free in home directory")
    out = Path(tempfile.mkdtemp(prefix="axe-nand-", dir=Path.home()))
    print("Private directory:", out, flush=True)
    cmd = ["ssh", "-nxT", "-oBatchMode=yes", "-oConnectTimeout=6",
           "-oServerAliveInterval=10", "--", "root@" + args.host, REMOTE]
    with subprocess.Popen(cmd, stdout=subprocess.PIPE) as proc:
        unsafe, sums = snapshot(proc.stdout, out)
        if proc.wait():
            raise ValueError("Remote command failed")
    finish(out, unsafe, sums)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, tarfile.TarError, subprocess.SubprocessError) as error:
        raise SystemExit(f"INCOMPLETE: {error}")
