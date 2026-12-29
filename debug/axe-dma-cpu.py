#!/usr/bin/env python3
"""Compare compatible DMA monitoring on the .3 during one continuous soak."""
from pathlib import Path
import argparse
from concurrent.futures import ThreadPoolExecutor
from threading import Event
import os
import runpy
import signal
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
HOST = "192.168.1.3"
SUITE = runpy.run_path(str(HERE / "axe-acceptance.py"))
PARAM = "/sys/module/idl4k_nim/parameters/dma_cc"
DMA_STATS = """
rotate=/sys/module/idl4k_nim/parameters/rotate_drain
if test -r "$rotate"; then echo "rotate_drain=$(cat "$rotate")"; fi
cat /proc/axe_flow
"""
# A PID may disappear after glob expansion. Skip that file, not the rest
# of the process list (BusyBox awk exits on an unreadable input file).
STATS = r"""
grep '^cpu ' /proc/stat
for f in /proc/[0-9]*/stat; do
    IFS= read -r row < "$f" || continue
    printf '%s\n' "$row"
done 2>/dev/null | awk '$2=="(axe-dvb-xp70)" || $2=="(minisatip)" {print $2,$1,$14,$15}'
""" + DMA_STATS


def dma_snapshot(raw, mode):
    result = {}
    flow = [dict(p.split("=") for p in line.split())
            for line in raw.splitlines() if line.startswith("adapter=")]
    if {r["adapter"] for r in flow} != set("0123") or len(flow) != 4:
        raise ValueError("missing adapter")
    for r in flow:
        if r.get("dma_cc") != ("1" if mode == "Y" else "0"):
            raise ValueError("unexpected dma_cc")
        for key in ("fast", "fallback", "cc_packets", "cc_start_gaps", "cc_gaps", "cc_headers"):
            if key not in r:
                raise ValueError(f"adapter {r['adapter']}: missing {key}")
            result[key+r["adapter"]] = int(r[key])
    return result


def snapshot(raw, mode):
    result = dma_snapshot(raw, mode)
    rows = [line.split() for line in raw.splitlines() if line.strip()]
    cpu = next((row for row in rows if row[0] == "cpu"), [])
    if len(cpu) < 9:
        raise ValueError("missing or incomplete /proc/stat CPU counters")
    ticks = list(map(int, cpu[1:9]))
    result.update(total=sum(ticks), idle=ticks[3]+ticks[4])
    for name in ("axe-dvb-xp70", "minisatip"):
        matches = [r for r in rows if r[0] == f"({name})"]
        if len(matches) != 1 or len(matches[0]) != 4:
            raise ValueError(f"expected one CPU sample for {name}, got {matches!r}")
        row = matches[0]
        result[name] = int(row[2])+int(row[3])
        result[name+"_pid"] = int(row[1])
    return result


def report(a, b, seconds, mode):
    if any(a[k] != b[k] for k in a if k.endswith("_pid")):
        raise ValueError("process changed")
    d = {k: b[k]-a[k] for k in a}
    total = d["total"]
    def per(key):
        return [d[key+i] % (1 << 32) for i in "0123"]
    rate = (sum(per("fast")) + sum(per("fallback"))) * 188 * 8 / seconds / 1e6
    print(f"dma_cc={mode} busy={100*(total-d['idle'])/total:.2f}% "
          f"XP70={100*d['axe-dvb-xp70']/total:.2f}% mini={100*d['minisatip']/total:.2f}% "
          f"DMA={rate:.2f} Mbit/s checked={per('cc_packets')} "
          f"start={per('cc_start_gaps')} gaps={per('cc_gaps')} headers={per('cc_headers')}",
          flush=True)
    if any(bool(n) != (mode == "Y") for n in per("cc_packets")):
        raise ValueError("unexpected CC packet deltas")


def startup(suite, out):
    suite.phase = "four-stream startup"
    try:
        suite.remote(f"echo Y > {PARAM}")
        before = dma_snapshot(suite.remote(DMA_STATS), "Y")
        suite.sample()
        run = subprocess.run(
            ["python3", "-u", str(HERE/"axe-direct-quad.py"), HOST, "--soak", "30"],
            env=dict(os.environ, AXE_EVIDENCE=str(out)), timeout=120)
        after = dma_snapshot(suite.remote(DMA_STATS), "Y")
        for i in "0123":
            delta = {k: (after[k+i]-before[k+i]) % (1 << 32)
                     for k in ("cc_packets", "cc_start_gaps", "cc_gaps", "cc_headers")}
            print(f"FE{int(i)+1}", delta, flush=True)
        suite.sample()
        if run.returncode:
            raise ValueError("four-stream startup failed; see client output above")
        if any(before["cc_packets"+i] == after["cc_packets"+i] for i in "0123"):
            raise ValueError("missing DMA samples")
    finally:
        suite.remote(f"echo N > {PARAM}")


def staggered(suite, out, order="3421", swap_zdf=False, close_fe1=False):
    quad = runpy.run_path(str(HERE / "axe-direct-quad.py"))
    stop = Event()
    stop_fe1 = Event()
    closed_gaps = 0
    jobs = []
    start = time.monotonic()
    old = os.environ.get("AXE_EVIDENCE")
    os.environ["AXE_EVIDENCE"] = str(out)

    def counters(label):
        suite.phase = label
        now = suite.sample()
        raw = suite.remote(DMA_STATS)
        stamp = time.monotonic() - start
        with (out / "dma.log").open("a") as log:
            print(stamp, label, raw, file=log)
        current = dma_snapshot(raw, "Y")
        print(f"+{stamp:.1f}s {label} lock={now['lock']} FE1..4", end="")
        for key in ("cc_packets", "cc_start_gaps", "cc_gaps", "cc_headers"):
            delta = [(current[key+i]-previous[key+i]) % (1 << 32) for i in "0123"]
            print(f" {key}={delta}", end="")
        print(flush=True)
        previous.update(current)
        for job in jobs:
            if job.done():
                job.result()
                raise ValueError("stream ended early")

    try:
        suite.remote(f"echo Y > {PARAM}")
        previous = dma_snapshot(suite.remote(DMA_STATS), "Y")
        with ThreadPoolExecutor(4) as pool:
            try:
                stations = {1: "RTL", 2: "SAT3", 3: "ARD", 4: "ZDF"}
                if swap_zdf:
                    stations[2], stations[4] = stations[4], stations[2]
                for fe in map(int, order):
                    name = stations[fe]
                    ready = Event()
                    print(f"+{time.monotonic()-start:.1f}s adding FE{fe}", flush=True)
                    end = stop_fe1 if close_fe1 and fe == 1 else stop
                    jobs.append(pool.submit(quad["stream"], HOST, fe, quad[name], ready, end))
                    deadline = time.monotonic() + 25
                    while not ready.wait(0.2):
                        if jobs[-1].done() or time.monotonic() > deadline:
                            counters(f"FE{fe} timeout")
                            raise ValueError(f"FE{fe} not ready")
                    time.sleep(5)
                    counters(f"FE{fe} startup")
                    time.sleep(10)
                    counters(f"FE{fe} steady")
                if close_fe1:
                    if int(suite.sample()["lock"], 16) != 15:
                        raise ValueError("need four locks before closing FE1")
                    print("Closing FE1 only; keeping FE2/3/4 live", flush=True)
                    stop_fe1.set()
                    closed_gaps = jobs.pop(order.index("1")).result(timeout=15)
                    shared = (suite.base["version"] in ("100-rc14-21504", "100-rc15-21504", "100-rc16-21504", "100-rc17-21504", "100-rc20-21504", SUITE["MODULE"]) and
                              suite.base.get("input") == "1")
                    if shared:
                        sessions = runpy.run_path(str(HERE / "axe-power-test.py"))["session_counts"]
                        observe_until = time.monotonic() + 35
                    deadline = time.monotonic() + 65
                    while True:
                        now = suite.sample()
                        if int(now["lock"], 16) & 14 != 14:
                            raise ValueError("peer lock lost after closing FE1")
                        if shared:
                            if time.monotonic() >= observe_until and sessions(HOST) == (0, 1, 1, 1):
                                break
                        elif not int(now["commanded"], 16) & 1:
                            break
                        if time.monotonic() >= deadline:
                            raise ValueError("FE1 close not confirmed")
                        time.sleep(2)
                    counters("FE1 client released")
                    time.sleep(12)
                    counters("FE2/3/4 steady")
            finally:
                stop_fe1.set()
                stop.set()
        gaps = closed_gaps + sum(job.result() for job in jobs)
        if gaps:
            raise ValueError(f"{gaps} total client CC gaps")
        print("PASS staggered client continuity")
    finally:
        if old is None:
            os.environ.pop("AXE_EVIDENCE", None)
        else:
            os.environ["AXE_EVIDENCE"] = old
        suite.remote(f"echo N > {PARAM}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--staggered", action="store_true",
                       help="sample DMA after each start and after a quiet interval")
    parser.add_argument("--order", default="3421", metavar="3412",
                        help="frontend order for --staggered; stations stay on their frontends")
    parser.add_argument("--swap-zdf", action="store_true",
                        help="swap ZDF and 3sat on FE4/FE2 without changing user bands")
    modes.add_argument("--startup", action="store_true",
                        help="monitor all four starts and 30 seconds of streaming")
    parser.add_argument("--close-fe1", action="store_true",
                        help="close FE1 alone while monitoring the other three streams")
    args = parser.parse_args()
    if args.close_fe1 and not args.staggered:
        parser.error("--close-fe1 requires --staggered")
    if args.swap_zdf and not args.staggered:
        parser.error("--swap-zdf requires --staggered")
    if sorted(args.order) != list("1234") or (not args.staggered and args.order != "3421"):
        parser.error("use --staggered with a permutation of 1234")
    out = Path(tempfile.mkdtemp(prefix="axe-dma-cpu-"))
    print("CPU evidence:", out, flush=True)
    suite = SUITE["Suite"](HOST, out)
    suite.wait_idle()
    if suite.base["version"] not in ("100-rc13-21504", "100-rc14-21504", "100-rc15-21504", "100-rc16-21504", "100-rc17-21504", "100-rc20-21504", SUITE["MODULE"]) or suite.remote("cat "+PARAM).strip() != "N":
        raise ValueError("need compatible USB with dma_cc=N")
    raw = suite.remote(DMA_STATS)
    dma_snapshot(raw, "N")
    for line in raw.splitlines():
        if line.startswith("rotate_drain="):
            print(line, flush=True)
    if args.staggered:
        return staggered(suite, out, args.order, args.swap_zdf, args.close_fe1)
    if args.startup:
        return startup(suite, out)
    snapshot(suite.remote(STATS), "N")
    child = subprocess.Popen(["python3", "-u", str(HERE/"axe-acceptance.py"),
                              HOST, "--soak-only", "--soak", "600"], start_new_session=True)
    def wait(seconds):
        try:
            child.wait(timeout=seconds)
        except subprocess.TimeoutExpired:
            return
        raise ValueError("soak ended early")

    def sample(mode):
        if int(suite.sample()["lock"], 16) != 15:
            raise ValueError("lost lock")
        raw = suite.remote(STATS)
        stamp = time.monotonic()
        with (out/"cpu.log").open("a") as log:
            print(stamp, mode, raw, file=log)
        return stamp, snapshot(raw, mode)

    try:
        deadline = time.monotonic()+90
        while int(suite.sample()["lock"], 16) != 15:
            if time.monotonic() > deadline:
                raise ValueError("four locks not reached")
            wait(3)
        for index, mode in enumerate("NYYN", 1):
            print(f"{index}/4 dma_cc={mode}: settle 10s, measure 120s", flush=True)
            suite.remote(f"echo {mode} > {PARAM}")
            wait(10)
            start, a = sample(mode)
            wait(120)
            end, b = sample(mode)
            report(a, b, end-start, mode)
        if child.wait(timeout=210):
            raise ValueError("stream test failed; CPU measurements completed")
    finally:
        if child.poll() is None:
            os.killpg(child.pid, signal.SIGTERM)
            child.wait()
        suite.remote(f"echo N > {PARAM}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        raise SystemExit(f"FAIL: {exc}") from exc
