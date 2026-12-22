#!/usr/bin/env python3
"""Build a symbol-matched SH4 profiler for the static VDR package."""
import hashlib
import json
from pathlib import Path
import subprocess as sp
import sys
import tarfile

root = Path(__file__).resolve().parents[1]
out = root / "out"
prefix = str(out / "sh-sh4--musl--stable-2025.08-1/bin/sh4-linux-")
src = Path(sys.argv[1]).resolve()
dest = out / "axe-vdr-profile"
dest.mkdir(exist_ok=True)
binary = dest / "profile"
stripped = out / "vdr-sh4/profile-reference"
sp.run([prefix+"strip", "-o", stripped, src], check=True)
with tarfile.open(out / "axe-vdr-2.8.4-plugins-sh4.tar.gz") as pkg:
    data = pkg.extractfile("axe-vdr-2.8.4-plugins/vdr").read()
if data != stripped.read_bytes():
    sys.exit("VDR package mismatch")
digest = hashlib.sha256(data).hexdigest()
nm = sp.check_output([prefix+"nm", "-nSC", src], text=True)
with (out / "vdr-sh4/vdr-map.h").open("w") as f:
    print("static struct symbol { unsigned addr, size, hits; const char *name; } symbols[] = {", file=f)
    for line in nm.splitlines():
        fields = line.split(None, 3)
        if len(fields) == 4 and fields[2] in ("t","T","W"):
            print("{0x%s,0x%s,0,%s}," % (fields[0], fields[1], json.dumps(fields[3])), file=f)
    print("};", file=f)
sp.run([prefix+"gcc", "-static", "-Os", "-s", "-Wall", "-Wextra", "-Werror",
        "-I", out/"vdr-sh4", root/"debug/axe-vdr-profile.c", "-o", binary], check=True)
(dest/"run.sh").write_text(f"""#!/bin/sh
set -eu
cd "$(dirname "$0")"
pid=$(pidof vdr)
case "$pid" in ''|*[!0-9]*) echo "Expected one running VDR"; exit 1;; esac
echo '{hashlib.sha256(binary.read_bytes()).hexdigest()}  profile' | sha256sum -c -
echo "{digest}  /proc/$pid/exe" | sha256sum -c -
exec ./profile "$pid"
""")
print(dest, digest)
