"""Repeat the first HTTP 2413 cycle after verified SCR standby."""
import argparse
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
Suite = runpy.run_path(str(HERE / "axe-acceptance.py"))["Suite"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=5)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    out = Path(tempfile.mkdtemp(prefix="axe-first-"))
    print("Evidence:", out, flush=True)
    suite = Suite("192.168.1.3", out)
    initial = suite.sample()
    if (initial["version"] not in ("100-rc15-21504", "100-rc16-21504", "100-rc17-21504", "100-rc20-21504", "100-21504") or initial["profile"] != "SCR"
            or initial["slots"] != "0,3,2,1" or initial["input"] != "1"
            or initial["idle_pm"] != "Y"):
        sys.exit("Need RC15-RC17 or RC20 or build 100 SCR input 1, slots 0,3,2,1 and idle_pm=Y")
    suite.wait_idle()
    for i in range(1, args.runs + 1):
        suite.phase = f"start {i}/{args.runs}"
        print(suite.phase, "standby verified", flush=True)
        rc = subprocess.call([sys.executable, "-u", str(HERE / "axe-2413-series.pyz"),
                              suite.host, "--alternate", "--runs", "1"])
        print("Waiting for standby", flush=True)
        suite.wait_idle()
        if rc:
            sys.exit(rc)
    print(f"PASS {args.runs} first starts; standby verified")


if __name__ == "__main__":
    main()
