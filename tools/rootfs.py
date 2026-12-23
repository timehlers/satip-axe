"""Generate the initramfs manifest from the current kernel and native packages."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
from axe_version import stage, version

out = Path("out/build").resolve()
root = out / "root"
names = ("io_edgeport", "io_ti", "oti6858", "spcp8x5", "ti_usb_3410_5052")
entries = []
dirs = set()
firmware = set()


def field(module, key):
    return subprocess.check_output(["modinfo", "-F", key, module], text=True).strip()


def include(dest, source):
    dirs.update(Path(dest).parents)
    entries.append(f"file {dest} {source} 0644 0 0")


release = (out / "include/config/kernel.release").read_text().strip()
moddir = root / "lib/modules" / release
moddir.mkdir(parents=True, exist_ok=True)
paths = [Path(p).with_suffix(".ko") for p in (out / "modules.order").read_text().splitlines()]
expected = set(names) | {"cifs", "hfsplus", "fuse", "nls_cp850", "nls_cp852", "nls_cp857"}
expected.update(("sg", "i2c-dev", "usbmon", "softdog", "watchdog", "ipv6", "sit"))
expected.update(("stv0900", "idl4k-nim"))
expected.update(("lnbp21", "netconsole"))
if not expected <= {p.stem for p in paths}:
    sys.exit("Missing required module")
for rel in paths:
    if rel.is_absolute() or ".." in rel.parts:
        sys.exit("Unsafe module path")
    src = out / rel
    if not field(src, "vermagic").startswith(release + " ") or "SH4LE" not in field(src, "vermagic"):
        sys.exit(f"Unexpected module: {src}")
    firmware.update(field(src, "firmware").split())
    dst = moddir / "kernel" / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(src.read_bytes())
    include("/" + dst.relative_to(root).as_posix(), dst)

if set(moddir.rglob("*.ko")) != {moddir / "kernel" / p for p in paths}:
    sys.exit("Stale modules: use a clean staging root")
for name in ("modules.builtin", "modules.builtin.modinfo", "modules.order"):
    (moddir / name).write_bytes((out / name).read_bytes())
result = subprocess.run(["depmod", "-b", root, "-m", "/lib/modules", "-F",
                         out / "System.map", "-e", release], check=True,
                        stderr=subprocess.PIPE, text=True)
if result.stderr:
    sys.exit(result.stderr)
for name in ("modules.dep", "modules.alias", "modules.builtin"):
    dst = moddir / name
    include("/" + dst.relative_to(root).as_posix(), dst)
if len((moddir / "modules.dep").read_text().splitlines()) != len(paths):
    sys.exit("Incomplete modules.dep")

hashes = {name: digest for digest, name in
          (line.split() for line in Path("configs/firmware.sha256").read_text().splitlines())}
for name in sorted(firmware):
    if name not in hashes:
        sys.exit(f"Unpinned firmware: {name}")
    dst = Path("out/downloads/firmware") / name
    # The two MultiTech images are absent from the newer tree.
    rev = ("99d64b4f788c16e81b6550ef94f43c6b91cfad2d" if name.startswith("mts_mt9234")
           else "47f82709fc3e093d9c6aacf86b78cfd94cd362d4")
    if not dst.exists():
        if os.environ.get("OFFLINE") == "1":
            sys.exit(f"Offline: missing {dst}")
        url = f"https://gitlab.com/kernel-firmware/linux-firmware/-/raw/{rev}/{name}"
        data = subprocess.check_output(["curl", "-fsSL", "--retry", "3", url])
        if hashlib.sha256(data).hexdigest() != hashes[name]:
            sys.exit(f"Download hash mismatch: {name}")
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
    if hashlib.sha256(dst.read_bytes()).hexdigest() != hashes[name]:
        sys.exit(f"Cached firmware hash mismatch: {name}")
    include("/lib/firmware/" + name, dst.resolve())

userspace = Path("out/userspace").resolve()
html = userspace / "usr/share/minisatip/html"
for asset in sorted(html.iterdir()):
    if asset.is_file() and not asset.is_symlink():
        include("/" + asset.relative_to(userspace).as_posix(), asset)
for term in sorted((userspace / "usr/share/terminfo").glob("*/*")):
    if term.is_file():
        include("/" + term.relative_to(userspace).as_posix(), term)

Path("out/axe-stage").write_text(stage + "\n")
lines = Path("configs/rootfs.list").read_text().splitlines()
# Explicit links and standalone programs take precedence over applet links.
installed = {Path(line.split()[1]).name for line in lines
             if line.startswith(("file ", "slink ")) and
             Path(line.split()[1]).parent.name in ("bin", "sbin")}
for link in sorted((userspace / "busybox.links").read_text().splitlines()):
    if Path(link).name not in installed:
        lines.append(f"slink {link} /bin/busybox 0777 0 0")
if sys.argv[1:] == ["usb", "--diag"]:
    Path("out/diag-image").write_text(f"satip-axe-{version}-usb-diag.fw\n")
    lines.append("file /etc/axe-diag-image out/diag-image 0444 0 0")
    lines.append("file /etc/axe-lib/boot-diag rootfs/bin/axe-boot-diag 0755 0 0")
    lines.append("file /etc/axe-usb-test out/axe-stage 0444 0 0")
elif sys.argv[1:2] == ["usb"] and set(sys.argv[2:]) <= {"--wdt", "--firstboot"}:
    if os.environ.get("AXE_FIRST_KEY"):
        lines_key = Path(os.environ["AXE_FIRST_KEY"]).read_bytes().strip().splitlines()
        fields = lines_key[0].split() if len(lines_key) == 1 else []
        if len(fields) < 2 or fields[0] not in (b"ssh-ed25519", b"ssh-rsa"):
            sys.exit("AXE_FIRST_KEY requires one OpenSSH Ed25519 or RSA public key")
        key = b" ".join(fields[:2]) + b"\n"
        subprocess.run(["ssh-keygen", "-lf", "-"], input=key, check=True)
        Path("out/axe-first.pub").write_bytes(key)
        lines.append("file /etc/axe-first.pub out/axe-first.pub 0444 0 0")
    lines.append("file /etc/axe-usb-test out/axe-stage 0444 0 0")
    if "--firstboot" in sys.argv:
        lines.append("file /etc/axe-firstboot-ram out/axe-stage 0444 0 0")
    if "--wdt" in sys.argv:
        lines.append("file /etc/axe-usb-wdt out/axe-stage 0444 0 0")
elif sys.argv[1:] != ["release"]:
    sys.exit("expected usb or release")
for i, line in enumerate(lines):
    fields = line.split()
    if not fields or fields[0].startswith("#"):
        continue
    if fields[0] == "dir":
        dirs.discard(Path(fields[1]))
    elif fields[0] == "file":
        fields[2] = str(Path(fields[2]).resolve(strict=True))
        lines[i] = " ".join(fields)
dirs.discard(Path("/"))
lines.extend(f"dir {path} 0755 0 0" for path in sorted(dirs))
# Linux extracts newc in order and does not create missing parents.
manifest = lines + entries
parents = {Path("/")}
for number, line in enumerate(manifest, 1):
    if not line.strip() or line.lstrip().startswith("#"):
        continue
    kind, name = line.split()[:2]
    path = Path(name)
    if path.parent not in parents:
        sys.exit(f"rootfs.list:{number}: missing directory {path.parent} before {path}")
    if kind == "dir":
        parents.add(path)
Path("out/rootfs.list").write_text("\n".join(manifest) + "\n")
