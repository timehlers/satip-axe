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


def detect_slot(source="bootcmd"):
    # Rev47 test can return success for BOTH = and != on multiword values.
    # Consume exactly one word per transition. No transition out of a
    # terminal state: extra words (including a second slot) invalidate it.
    transitions = [
        ("start", "run", "usb"),
        ("usb", "updatefw;nboot.jffs2", "normal"),
        ("usb", "updatefw;", "factory"),
        ("factory", "nboot.jffs2", "factory_addr"),
        ("normal", "$load_addr", "normal_slot"),
        ("factory_addr", "$load_addr", "factory_slot"),
    ]
    for slot in ("fw1", "fw2"):
        transitions += [("normal_slot", slot + "-nand0", slot),
                        ("factory_slot", slot + "-nand0;", slot)]
    lines = ["if setenv axephase start; then", f"for axeword in ${source}; do"]
    for state, word, result in transitions:
        lines += [f"""if test "$axephase" = {state} && test "$axeword" = '{word}'; then""",
                  f"if setenv axephase {result}; then echo AXE {result}; else exit; fi", "else"]
    return lines + ["if setenv axephase invalid; then echo AXE invalid; else exit; fi"] + [
        "fi"] * len(transitions) + ["done", "else", "exit", "fi"]


def select_slot(slot, success):
    new = f"run updatefw;nboot.jffs2 $load_addr {slot}-nand0"
    return [f"if setenv bootcmd '{new}'; then",
            *detect_slot(), f'if test "$axephase" = {slot}; then',
            "setenv axephase",
            "if saveenv; then", *success,
            "else", "echo AXE saveenv failed", "fi",
            "else", "echo AXE bootcmd mismatch", "fi",
            "else", "echo AXE setenv failed", "fi"]


def flash_commands(slot, name, data, mode):
    if slot not in ("fw1", "fw2"):
        raise ValueError("invalid firmware slot")
    active = f'test "$axephase" = {slot}'
    peer = "fw2" if slot == "fw1" else "fw1"
    inactive = f'test "$axephase" = {peer}'
    if mode not in ("inactive", "always", "rotate", "preflight", "activate"):
        raise ValueError("invalid flash mode")
    inactive_only = mode == "inactive"
    size = len(data)
    padded = (size + 2047) & ~2047
    # Script at 84000000; CRC scratch at 84010000. Use separate 32 MiB
    # windows for the USB image and the independent NAND readback.
    guards = [
        'test "$autostart" = yes',
        'test "$load_addr" = 0x84000000',
        # Rev47 hush splits the embedded quotes even in a quoted self-test.
        "printenv updatefw",
        'test "$mtdids" = nand0=gen_nand.1',
        f"""test "$mtdparts" = '{LAYOUT}'""",
    ]
    read = f"nand read.jffs2 82000000 {slot}-nand0 {padded:x}"
    if mode == "activate":
        # Bound the read and check the packaged image CRC before iminfo
        # interprets the NAND header's payload length.
        checks = [inactive, *guards, f"mw.b 82000000 00 {padded:x}", read,
                  f"crc32 82000000 {size:x} 84010000",
                  f"itest.l *84010000 == {zlib.crc32(data):08x}", "iminfo 82000000"]
        lines = detect_slot()
        for guard in checks:
            lines.append(f"if {guard}; then")
        lines += select_slot(slot, [f"echo AXE selected {slot}", "reset"])
        for guard in reversed(checks):
            lines += ["else", f"echo AXE activation skipped at {guard.split()[0]}", "fi"]
        return lines
    guards += [
        "setenv filesize",
        f"fatload usb 0:1 85000000 {name} {size+1:x}",
        f'itest.l "$filesize" == {size:x}',
        f"crc32 85000000 {size:x} 84010000",
        f"itest.l *84010000 == {zlib.crc32(data):08x}",
        "iminfo 85000000",
    ]
    if padded != size:
        guards.append(f"mw.b {0x85000000+size:x} ff {padded-size:x}")
    compare = f"cmp.b 85000000 82000000 {padded:x}"
    lines = detect_slot()
    if mode != "always":
        guards.insert(0, inactive)
    else:
        lines += [f"if {active}; then", "echo AXE overwriting default slot",
                  "else", f"if {inactive}; then", "echo AXE switching slots",
                  "else", "echo AXE unknown bootcmd", "exit", "fi", "fi"]
    for guard in guards:
        lines.append(f"if {guard}; then")
    lines.append(f"echo AXE {mode} target {slot}")
    if mode == "preflight":
        lines += [f"if mw.b 82000000 00 {padded:x}; then",
                  f"if cp.b 85000000 82000000 {padded:x}; then",
                  f"if {compare}; then",
                  f"echo AXE preflight PASS target {slot} - no NAND access",
                  "else", "echo AXE compare failed", "fi",
                  "else", "echo AXE RAM copy failed", "fi",
                  "else", "echo AXE RAM clear failed", "fi"]
        for guard in reversed(guards):
            lines += ["else", f"echo AXE stopped at {guard.split()[0]}", "fi"]
        return lines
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
        f"mw.b 82000000 00 {padded:x}",
        read,
        compare,
        f"crc32 82000000 {size:x} 84010000",
        f"itest.l *84010000 == {zlib.crc32(data):08x}",
        "iminfo 82000000",
    ]
    for guard in verify:
        lines.append(f"if {guard}; then")
    # Readback ends below the script at 84000000, away from rev47's
    # boot_params at 87ddffb4. Boot the identical USB buffer instead:
    # kernel decompression at 81000000 can overwrite the readback.
    success = [f"echo AXE verified and selected {slot}"]
    if inactive_only:
        success.append("reset")
    else:
        success += ["setenv verify yes", "bootm 85000000"]
    if mode == "always":
        lines += [f"if {active}; then", *success, "else"]
    lines += select_slot(slot, success)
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
        for mode, prefix in (("always", "flash"), ("inactive", "flash-inactive"),
                             ("activate", "only-activate")):
            files[f"{prefix}-{slot}.scr"] = flash_script(
                flash_commands(slot, image.name, data, mode),
                f"AXE IDL4K activate {slot}" if mode == "activate" else f"AXE IDL4K flash {mode} {slot}")
    # One branch only, even if bootm returns after changing bootcmd.
    rotate = [*detect_slot(), 'if test "$axephase" = fw1; then',
              *flash_commands("fw2", image.name, data, "rotate"),
              "else", 'if test "$axephase" = fw2; then',
              *flash_commands("fw1", image.name, data, "rotate"),
              "else", "echo AXE unknown bootcmd", "fi", "fi"]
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
