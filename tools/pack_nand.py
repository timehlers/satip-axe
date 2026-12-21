"""Build the IDL4K NAND ZIP. Never ship an automatically executed idl4k.scr."""
import argparse
import hashlib
from pathlib import Path
import re
import zipfile
import zlib

from check_image import check
from pack_usb_boot import autoscr


LAYOUT = ("mtdparts=gen_nand.1:128k(env-nand0),4M(system-nand0),"
          "32M(fw1-nand0),32M(fw2-nand0),-(data-nand0)")
UPDATE = ('usb start;set filesize;fatload usb 0 $load_addr idl4k.scr;'
          'if test "${filesize}" != ""; then autoscr $load_addr; fi')


def boot_guard(slot):
    if slot not in ("fw1", "fw2"):
        raise ValueError("invalid firmware slot")
    normal = f"run updatefw;nboot.jffs2 $load_addr {slot}-nand0"
    factory = f"run updatefw; nboot.jffs2 $load_addr {slot}-nand0;"
    return f"""test "$bootcmd" = '{normal}' || test "$bootcmd" = '{factory}'"""


def flash_commands(slot, name, data, mode):
    active = boot_guard(slot)
    peer = "fw2" if slot == "fw1" else "fw1"
    inactive = boot_guard(peer)
    new = f"run updatefw;nboot.jffs2 $load_addr {slot}-nand0"
    if mode not in ("inactive", "always", "rotate"):
        raise ValueError("invalid flash mode")
    inactive_only = mode == "inactive"
    size = len(data)
    padded = (size + 2047) & ~2047
    # Script at 84000000; CRC scratch at 84010000. Use separate 32 MiB
    # windows for the USB image and the independent NAND readback.
    guards = [
        'test "$autostart" = yes',
        'test "$load_addr" = 0x84000000',
        f"""test "$updatefw" = '{UPDATE} '""",
        'test "$mtdids" = nand0=gen_nand.1',
        f"""test "$mtdparts" = '{LAYOUT}'""",
        "setenv filesize",
        f"fatload usb 0:1 85000000 {name} {size+1:x}",
        f'itest.l "$filesize" == {size:x}',
        f"crc32 85000000 {size:x} 84010000",
        f"itest.l *84010000 == {zlib.crc32(data):08x}",
        "iminfo 85000000",
    ]
    if padded != size:
        guards.append(f"mw.b {0x85000000+size:x} ff {padded-size:x}")
    read = f"nand read.jffs2 87000000 {slot}-nand0 {padded:x}"
    compare = f"cmp.b 85000000 87000000 {padded:x}"
    lines = [f"echo AXE flash {mode} {slot}"]
    if mode != "always":
        guards.insert(0, inactive)
    else:
        lines += [f"if {active}; then", "echo AXE overwriting default slot",
                  "else", f"if {inactive}; then", "echo AXE switching slots",
                  "else", "echo AXE unknown bootcmd", "exit", "fi", "fi"]
    for guard in guards:
        lines.append(f"if {guard}; then")
    # A previous saveenv may have failed after a successful write.
    # Require a fresh read/compare even when skipping the erase.
    if inactive_only:
        lines += [f"if {read} && {compare}; then", "echo AXE image already present", "else"]
    lines += [
        f"if nand erase {slot}-nand0; then",
        f"if nand write.jffs2 85000000 {slot}-nand0 {padded:x}; then",
        "echo AXE written",
        "else", "echo AXE write failed", "exit", "fi",
        "else", "echo AXE erase failed", "exit", "fi",
    ]
    if inactive_only:
        lines.append("fi")
    verify = [
        f"mw.b 87000000 00 {padded:x}",
        read,
        compare,
        f"crc32 87000000 {size:x} 84010000",
        f"itest.l *84010000 == {zlib.crc32(data):08x}",
        "iminfo 87000000",
    ]
    for guard in verify:
        lines.append(f"if {guard}; then")
    # Never reset into an armed unconditional script. Boot verified RAM
    # readback directly, even on the first boot after switching slots.
    success = [f"echo AXE verified and selected {slot}"]
    if inactive_only:
        success.append("reset")
    else:
        success += ["setenv verify yes", "bootm 87000000"]
    if mode == "always":
        lines += [f"if {active}; then", *success, "else"]
    lines += [f"if setenv bootcmd '{new}'; then",
              f"""if test "$bootcmd" = '{new}'; then""",
              "if saveenv; then", *success,
              "else", "echo AXE saveenv failed", "fi",
              "else", "echo AXE bootcmd mismatch", "fi",
              "else", "echo AXE setenv failed", "fi"]
    if mode == "always":
        lines.append("fi")
    for guard in reversed(guards + verify):
        lines += ["else", f"echo AXE stopped at {guard.split()[0]}", "fi"]
    return lines


def flash_script(lines, title):
    return autoscr(("\n".join(lines) + "\n").encode("ascii"), title.encode("ascii"))


def package(image):
    if not re.fullmatch(r"satip-axe-[0-9]+(?:-rc[0-9]+)?-nand\.fw", image.name):
        raise ValueError("expected satip-axe-VERSION-nand.fw")
    check(image)
    data = image.read_bytes()
    if len(data) >= 32 * 1024 * 1024 or not data[32:64].startswith(b"AXE NAND IDL4K "):
        raise ValueError("expected IDL4K NAND image within slot size")
    files = {image.name: data}
    for slot in ("fw1", "fw2"):
        for mode, prefix in (("always", "flash"), ("inactive", "flash-inactive")):
            files[f"{prefix}-{slot}.scr"] = flash_script(
                flash_commands(slot, image.name, data, mode), f"AXE IDL4K flash {mode} {slot}")
    # One branch only, even if bootm returns after changing bootcmd.
    rotate = [f"if {boot_guard('fw1')}; then",
              *flash_commands("fw2", image.name, data, "rotate"),
              "else", *flash_commands("fw1", image.name, data, "rotate"), "fi"]
    files["flash-rotate.scr"] = flash_script(rotate, "AXE IDL4K flash rotate")
    manifest = "".join(f"{hashlib.sha256(blob).hexdigest()}  {name}\n"
                       for name, blob in files.items())
    with zipfile.ZipFile(image.with_suffix(".zip"), "w") as archive:
        for name, blob in files.items():
            archive.writestr(name, blob)
        archive.writestr(image.name + ".sha256", manifest.splitlines(True)[0])
        archive.writestr("SHA256SUMS", manifest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    package(parser.parse_args().image)
