#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run against an otherwise idle four-input Astra receiver booted from USB or NAND."""
import argparse
import concurrent.futures
import ipaddress
import json
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
import threading
import time


HERE = Path(__file__).resolve().parent
version_file = HERE / "axe_version.py"
if not version_file.exists():
    version_file = HERE.parent / "tools/axe_version.py"
build = runpy.run_path(str(version_file))
MODULE = build["version"] + "-21504"
SERIES = runpy.run_path(str(HERE / "axe-stream-series.py"))

# Do not log command lines: JESS entries may contain PINs.
SAMPLE = r"""
set -eu
test "$(cat /etc/axe-stage)" = @STAGE@
cd /sys/module/idl4k_nim
echo version=$(cat version)
cd parameters
if test -r parked_mask; then echo parked_mask=$(cat parked_mask); fi
for f in standby standby_fault open_mask idle_pm sec_send_errors; do
    echo "$f=$(cat "$f")"
done
pid=$(pidof minisatip)
test -r "/proc/$pid/cmdline"
echo pid=$pid
tr '\000' '\n' < "/proc/$pid/cmdline" | awk '
    prev=="-e" {print "adapters=" $0}
    $0=="-j" || $0=="-u" || $0=="-A" {print "switch=" $0}
    {prev=$0}'
cat /proc/axe_sec
awk '{print "live=" $1 "," $2 "," $3, "adds=" $4, "removes=" $5}' /proc/axe_live
awk '{print "uptime=" $1}' /proc/uptime
awk '/^MemAvailable:/ {print "available_kB=" $2}' /proc/meminfo
cat /proc/axe_flow
cat /proc/axe_tune
if test -r pool_stats; then cat pool_stats; fi
""".replace("@STAGE@", build["stage"])


def parse(text):
    fields = {}
    flow = []
    pending = {}
    grows = {}
    frees = {}
    for line in text.splitlines():
        if line.startswith("adapter="):
            flow.append(dict(item.split("=", 1) for item in line.split()))
        elif line.startswith("cascade ad="):
            row = dict(item.split("=", 1) for item in line.split()[1:])
            pending[row["ad"]] = int(row["pending_B"])
        elif line.startswith("ad="):
            row = dict(item.split("=", 1) for item in line.split())
            grows[row["ad"]] = int(row["grows"])
            frees[row["ad"]] = int(row["frees"])
        elif line.startswith(("budget ", "recycle ")):
            continue
        elif "=" in line:
            fields.update(item.split("=", 1) for item in line.split())
    if len(flow) != 4 or {r["adapter"] for r in flow} != set("0123"):
        raise ValueError("incomplete /proc/axe_flow")
    fields["flow"] = {r["adapter"]: [int(r[k]) for k in ("bad", "full")] for r in flow}
    if fields["version"] == MODULE:
        if set(pending) != set("0123") or set(grows) != set("0123"):
            raise ValueError("incomplete DVR pool_stats")
        loans, limit = map(int, fields["loans"].split("/"))
        if not 0 <= loans <= limit:
            raise ValueError("invalid DVR loan count")
        fields["pool_idle"] = loans == 0 and not any(pending.values()) and grows == frees
        fields["pool_grows"] = sum(grows.values())
        errors = ("dvr_overflows", "dvr_error_bytes", "dvr_short", "dvr_skipped")
        fields["dvr"] = {(r["adapter"], k): int(r[k]) for r in flow for k in errors}
    fields["profile"] = {"-j": "JESS", "-u": "SCR"}.get(fields.get("switch"), fields.get("mode"))
    return fields


def validate(now, base):
    if (now["version"] not in ("100-rc12-21504", "100-rc13-21504", "100-rc14-21504", "100-rc15-21504", "100-rc16-21504", "100-rc17-21504", "100-rc18-21504", "100-rc19-21504", "100-rc20-21504", MODULE) or now["adapters"] != "0-3"
            or now.get("switch") == "-A" or now["profile"] not in ("SCR", "JESS", "direct", "quattro")):
        raise ValueError("need compatible, four Astra frontends, no fixed source map")
    if (now["enabled"] != "1" or not now["live"].startswith("1,0,")
            or now["standby_fault"] != "N" or now["rc"] != "0"):
        raise ValueError("SEC, standby or LIVE failure")
    if now.get("push_failures") != "0":
        raise ValueError(f"XP70 push_failures={now.get('push_failures', 'missing')}")
    if base:
        for key in ("version", "profile", "pid", "slots", "input", "sec_send_errors", "flow"):
            if now.get(key) != base.get(key):
                raise ValueError(f"{key} changed: {base.get(key)} -> {now.get(key)}")
        for (ad, key), value in now.get("dvr", {}).items():
            old = base["dvr"][ad, key]
            if old != value:
                raise ValueError(f"adapter {ad} {key} changed: {old} -> {value}")
        if float(now["uptime"]) < float(base["uptime"]):
            raise ValueError("box rebooted")


def cable_pm(now):
    return now["version"] in ("100-rc17-21504", "100-rc18-21504", "100-rc19-21504", "100-rc20-21504", MODULE) and now["profile"] in ("direct", "quattro")


def cable_active(now, mask):
    if (now["standby"] != "N" or int(now["open_mask"]) != mask
            or int(now["parked_mask"]) != (15 ^ mask)
            or int(now["commanded"], 16) != mask or int(now["lock"], 16) != mask
            or now["failed_steps"] != "00000"):
        return False
    # FE3 alone: ARD HL. Soak: FE1 RTL HH, FE2 3sat VL, FE3/4 ARD/ZDF HL.
    if now["profile"] == "direct":
        expected = ("0,0,18,0", "0") if mask == 4 else ("18,13,18,18", "1")
    else:
        users = tuple(int(now[p], 16) for p in ("HH", "VH", "HL", "VL"))
        if users != ((0, 0, 4, 0) if mask == 4 else (1, 0, 12, 2)):
            return False
        expected = ("18,13,18,13", "3")
        if now["plane_pm"] == "1":
            expected = ("0,0,18,0", "0") if mask == 4 else ("18,0,18,13", "1")
    return (now["volts"], now["high"]) == expected


def idle(now):
    if not now.get("pool_idle", True):
        return False
    if now["live"] != "1,0,0" or int(now["lock"], 16) or int(now["commanded"], 16):
        return False
    if cable_pm(now):
        return (now["idle_pm"] == now["standby"] == "Y" and now["open_mask"] == "0"
                and now["volts"] == "0,0,0,0" and now["high"] == "0"
                and now["failed_steps"] == "00000")
    if now["profile"] == "quattro":
        return now["volts"] == "18,13,18,13" and now["high"] == "3"
    if now["profile"] == "direct":
        return now["volts"] == "0,0,0,0"
    return now["volts"] == "0" and now["open_mask"] == "0" and (
        now["idle_pm"] == "N" or now["standby"] == "Y")


def relay(pipe, path):
    with pipe, path.open("a") as log:
        for line in pipe:
            print(line, end="", flush=True)
            print(time.time(), line.rstrip(), file=log, flush=True)


class Suite:
    def __init__(self, host, out):
        self.host = host
        self.out = out
        self.base = None
        self.phase = "preflight"

    def remote(self, script):
        cmd = ["ssh", "-xT", "-oBatchMode=yes", "-oConnectTimeout=5", "root@" + self.host, "sh"]
        return subprocess.run(cmd, input=script, universal_newlines=True, timeout=25,
                              stdout=subprocess.PIPE, check=True).stdout

    def sample(self):
        raw = self.remote(SAMPLE)
        with (self.out / "samples.jsonl").open("a") as log:
            print(json.dumps({"time": time.time(), "phase": self.phase, "raw": raw}), file=log)
        now = parse(raw)
        validate(now, self.base)
        if not self.base:
            self.base = now
            print(now["version"], now["profile"], "slots", now.get("slots", "-"),
                  "input", now.get("input", "-"), flush=True)
        return now

    def wait_idle(self):
        end = time.monotonic() + 100
        now = self.sample()
        while not idle(now):
            if time.monotonic() >= end:
                raise ValueError("not idle after 100s; check viewers, standby and DVR pool_stats")
            time.sleep(5)
            now = self.sample()
        if "pool_idle" in now:
            growth = now["pool_grows"] - self.base["pool_grows"]
            print(f"PASS DVR pool idle, no new DVR errors; extra allocations since start: {growth}", flush=True)
        if cable_pm(self.base):
            print("PASS standby, all four feeds and tones off (driver state)", flush=True)

    def reconnect(self):
        url = f"http://{self.host}:8080/?{SERIES['QUERY']}"
        path = self.out / "reopen.ts"
        before = self.sample()
        for i in range(1, 4):
            self.phase = f"FE1 reopen {i}/3"
            print("---", self.phase, flush=True)
            try:
                print(SERIES["capture"](url, path, 8), flush=True)
            except SERIES["Gap"] as exc:
                raise ValueError(f"CC gap: {exc}") from exc
            deadline = time.monotonic() + 45
            while True:
                now = self.sample()
                if now["live"] == "1,0,0":
                    break
                if time.monotonic() >= deadline:
                    raise ValueError("filters still active after disconnect")
                time.sleep(1)
            adds = int(now["adds"]) - int(before["adds"])
            removes = int(now["removes"]) - int(before["removes"])
            if adds < 1 or adds != removes:
                raise ValueError(f"PID lifecycle adds={adds} removes={removes}")
            print(f"Released {removes} PID slots, standby={now['standby']}", flush=True)
            before = now
            path.unlink()
        self.wait_idle()

    def run(self, args):
        self.wait_idle()
        checks = []
        if not args.soak_only:
            print(self.remote((HERE / "check-userspace.sh").read_text()), flush=True)
            self.reconnect()
            checks.append(("shared and zapping", ["--stability"]))
            if self.base["profile"] == "quattro":
                checks.append(("matrix", ["--quattro"]))
            elif self.base["profile"] == "direct":
                checks.append(("direct", []))
        checks.append(("four steady streams", ["--soak", str(args.soak)]))
        for self.phase, options in checks:
            print("---", self.phase, flush=True)
            cmd = ["python3", "-u", str(HERE / "axe-direct-quad.py"), self.host] + options
            with subprocess.Popen(cmd, env=dict(os.environ, AXE_EVIDENCE=str(self.out)),
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True) as child:
                reader = threading.Thread(target=relay, args=(child.stdout, self.out / "streams.log"))
                reader.start()
                try:
                    four = False
                    partial = False
                    start = time.monotonic()
                    progress = start + 300
                    while child.poll() is None:
                        now = self.sample()
                        all_live = int(now["lock"], 16) == 15 and int(now["live"].split(",")[2]) > 0
                        four |= all_live
                        if cable_pm(now):
                            if "--stability" in options and cable_active(now, 4):
                                partial = True
                            if "--soak" in options and all_live and not cable_active(now, 15):
                                raise ValueError("unexpected four-feed power or routing state")
                        if args.soak_only:
                            t = time.monotonic()
                            if t - start > args.soak + 150:
                                raise ValueError("stream test exceeded deadline")
                            if t >= progress:
                                print(f"{int(t-start)}/{args.soak}s lock={now['lock']} "
                                      f"MemAvailable={now['available_kB']} KiB", flush=True)
                                progress = t + 300
                        try:
                            child.wait(timeout=60 if args.soak_only and four else 10)
                        except subprocess.TimeoutExpired:
                            pass
                    if child.returncode or not four:
                        raise ValueError(f"{self.phase}: rc={child.returncode} observed_four={four}")
                    if cable_pm(self.base) and "--stability" in options:
                        if not partial:
                            raise ValueError("FE3 alone with FE1/2/4 parked not observed")
                        print("PASS FE3 alone with FE1/2/4 parked", flush=True)
                finally:
                    if child.poll() is None:
                        child.kill()
                    reader.join()
            self.wait_idle()
        if args.soak_only:
            print("Returned to idle", flush=True)
            return
        for run in range(1, args.starts + 1):
            self.phase = f"ARD {run}/{args.starts}"
            print("---", self.phase, flush=True)
            path = self.out / "ard.ts"
            url = f"http://{self.host}:8080/?{SERIES['QUERY']}"
            with concurrent.futures.ThreadPoolExecutor(1) as pool:
                job = pool.submit(SERIES["capture"], url, path, 20)
                concurrent.futures.wait([job], timeout=8)
                if not job.done():
                    if not int(self.sample()["lock"], 16) & 1:
                        raise ValueError("FE1 not locked during ARD capture")
                try:
                    print(job.result(), flush=True)
                except SERIES["Gap"] as exc:
                    raise ValueError(f"CC gap: {exc}") from exc
            path.unlink()
            self.wait_idle()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", type=ipaddress.IPv4Address)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--starts", type=int, default=5)
    modes.add_argument("--soak-only", action="store_true",
                       help="only run four steady streams with idle checks before and after")
    parser.add_argument("--soak", type=int, default=120, help="four-stream seconds")
    args = parser.parse_args()
    if args.starts < 0 or args.soak < 30:
        parser.error("starts >= 0 and soak >= 30")
    out = Path(tempfile.mkdtemp(prefix="axe-acceptance-"))
    print("Evidence:", out, flush=True)
    suite = Suite(str(args.host), out)
    try:
        suite.run(args)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
        if getattr(exc, "stdout", None):
            print(exc.stdout)
        raise SystemExit(f"FAIL {suite.phase}: {exc}; see {out}") from exc
    print("PASS", suite.base["profile"], "evidence:", out)


if __name__ == "__main__":
    main()
