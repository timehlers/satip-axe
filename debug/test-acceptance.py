#!/usr/bin/env python3
"""Exercise the acceptance gate with synthetic box samples, no SSH."""
from pathlib import Path
import runpy
import subprocess
import tempfile

suite = runpy.run_path(str(Path(__file__).with_name("axe-acceptance.py")))
subprocess.run(["sh", "-n"], input=suite["SAMPLE"], text=True, check=True)
with tempfile.TemporaryDirectory() as tmp:
    preflight = suite["SAMPLE"].split("cd /sys/module/", 1)[0].replace("/etc/", tmp + "/")
    stage = suite["build"]["stage"]
    for usb in (False, True):
        if usb:
            Path(tmp, "axe-usb-test").write_text(stage + "\n")
        for value in (stage, "0"):
            Path(tmp, "axe-stage").write_text(value + "\n")
            result = subprocess.run(["sh"], input=preflight, text=True)
            assert (result.returncode == 0) == (value == stage)
for mode in ("switch=-u volts=0", "switch=-j volts=0", "mode=direct volts=0,0,0,0",
             "mode=quattro volts=18,13,18,13 high=3"):
    raw = ("version=100-rc12-21504 standby=Y standby_fault=N open_mask=0 idle_pm=Y "
           "sec_send_errors=0 pid=241 adapters=0-3 uptime=45 live=1,0,0 "
           "enabled=1 commanded=0 lock=0 rc=0 " + mode + "\n")
    raw += "".join(f"adapter={a} bad=0 full=0\n" for a in range(4))
    base = suite["parse"](raw + "push_failures=0\n")
    suite["validate"](base, None)
    suite["validate"](base, base)
    assert suite["idle"](base)
    sample = raw.replace("100-rc12-", "100-rc13-").replace(
        "full=0", "full=0 dma_cc=1 cc_packets=390 cc_start_gaps=1 cc_gaps=0 cc_headers=0")
    current = suite["parse"](sample + "push_failures=0\n")
    suite["validate"](current, current)
    assert suite["idle"](current)
    rc14 = suite["parse"](sample.replace("100-rc13-", "100-rc14-") + "push_failures=0\n")
    suite["validate"](rc14, rc14)
    assert suite["idle"](rc14)
    for extra in ("", "push_failures=1", "push_failures=unknown"):
        for initial in (None, base):
            try:
                suite["validate"](suite["parse"](raw + extra), initial)
            except ValueError as exc:
                assert "push_failures" in str(exc)
            else:
                raise AssertionError((mode, extra))
    print(mode, "XP70 gate OK")

for profile, selective, volts, high in (
    ("direct", "0", "18,13,18,18", "1"),
    ("quattro", "0", "18,13,18,13", "3"),
    ("quattro", "1", "18,0,18,13", "1"),
):
    idle = dict(version="100-rc17-21504", profile=profile, plane_pm=selective,
                standby="Y", idle_pm="Y", open_mask="0", commanded="0", lock="0",
                failed_steps="00000", live="1,0,0", volts="0,0,0,0", high="0")
    assert suite["idle"](idle)
    assert not suite["idle"](dict(idle, standby="N"))
    fixed = profile == "quattro" and selective == "0"
    single = dict(idle, standby="N", open_mask="4", parked_mask="11",
                  commanded="4", lock="4", HH="0", VH="0", HL="4", VL="0",
                  volts=volts if fixed else "0,0,18,0", high=high if fixed else "0")
    assert suite["cable_active"](single, 4)
    assert not suite["cable_active"](dict(single, parked_mask="0"), 4)
    full = dict(single, open_mask="15", parked_mask="0", commanded="f", lock="f",
                HH="1", HL="c", VL="2", volts=volts, high=high)
    assert suite["cable_active"](full, 15)
    if profile == "quattro":
        assert not suite["cable_active"](dict(full, HL="4"), 15)
    print(profile, "plane_pm=" + selective, "RC17 standby and routing OK")
