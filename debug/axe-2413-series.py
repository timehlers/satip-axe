"""HTTP-only SCR comparison. No receiver configuration or service changes."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import redirect_stdout
import os
from pathlib import Path
import sys
import tempfile
from threading import Event, Lock
import time

if hasattr(__loader__, "archive"):
    import axe_quad as quad
else:
    import importlib.util
    spec = importlib.util.spec_from_file_location(
        "axe_quad", Path(__file__).with_name("axe-direct-quad.py"))
    quad = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(quad)


class Tee:
    def __init__(self, log):
        self.log = log
        self.lock = Lock()

    def write(self, text):
        with self.lock:
            self.log.write(text)
            return sys.__stdout__.write(text)

    def flush(self):
        self.log.flush()
        sys.__stdout__.flush()


def trial(host, spacing=20, after=45):
    start = time.monotonic()
    jobs = {}
    stop, close_one = Event(), Event()

    def check():
        for fe, job in jobs.items():
            if job.done():
                job.result()
                raise ValueError(f"FE{fe} ended early")

    def hold(seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            check()
            time.sleep(max(0, min(0.2, end - time.monotonic())))
        check()

    with ThreadPoolExecutor(4) as pool:
        try:
            for fe, station in ((2, quad.ZDF), (4, quad.SAT3), (1, quad.RTL), (3, quad.ARD)):
                ready = Event()
                print(f"+{time.monotonic()-start:.1f}s adding FE{fe}", flush=True)
                jobs[fe] = pool.submit(quad.stream, host, fe, station, ready,
                                       close_one if fe == 1 else stop)
                deadline = time.monotonic() + 25
                while not ready.wait(0.2):
                    check()
                    if time.monotonic() >= deadline:
                        raise TimeoutError(f"FE{fe} not ready")
                hold(spacing)
            print(f"+{time.monotonic()-start:.1f}s closing FE1 only", flush=True)
            close_one.set()
            gaps = jobs.pop(1).result(timeout=15)
            print(f"FE2/3/4 continue for {after}s", flush=True)
            hold(after)
        finally:
            close_one.set()
            stop.set()
    return gaps + sum(job.result() for job in jobs.values())


def rapid(host, cycles, switch, period=6):
    alternate = switch is None
    stations = {2: quad.ZDF, 4: quad.SAT3, 1: quad.RTL, 3: quad.ARD}
    peers = []
    stop = Event()
    start = time.monotonic()
    affected = set()
    marks = [(start, 0, "baseline")]
    lock = Lock()

    def mark(i, phase, fe):
        phase = f"{phase} FE{fe}"
        with lock:
            now = time.monotonic()
            marks.append((now, i, phase))
        print(f"+{now-start:.3f}s {i}/{cycles} {phase}", flush=True)

    def gap(fe, pid, now):
        with lock:
            when, i, phase = next(m for m in reversed(marks) if m[0] <= now)
            affected.add(i)
        print(f"GAP cycle={i} phase={phase} +{now-when:.3f}s FE{fe} PID={pid}", flush=True)

    def wait_until(end, ready=None):
        while True:
            for job in peers:
                if job.done():
                    job.result()
                    raise ValueError("stream ended early")
            if ready is not None and ready.is_set():
                return
            left = end - time.monotonic()
            if left <= 0:
                if ready is not None:
                    raise TimeoutError("no valid TS in 25s")
                return
            time.sleep(min(left, 0.1))

    def launch(fe, done):
        ready = Event()
        peers.append(pool.submit(quad.capture, host, fe, stations[fe], ready, done, 0, gap))
        wait_until(time.monotonic() + 25, ready)

    print("HTTP cycles only; hardware standby not verified", flush=True)
    with ThreadPoolExecutor(4) as pool:
        active = []
        try:
            for fe in stations:
                if fe not in ((1, 3) if alternate else (switch,)):
                    launch(fe, stop)
            wait_until(time.monotonic() + 5)
            first = time.monotonic()
            gaps = 0
            for i in range(1, cycles + 1):
                order = ((1, 3) if i % 2 else (3, 1)) if alternate else (switch,)
                begin = time.monotonic()
                for fe in order:
                    off = Event()
                    active.append((fe, off))
                    mark(i, "start", fe)
                    launch(fe, off)
                    wait_until(time.monotonic() + 1)
                while active:
                    fe, off = active[-1]
                    mark(i, "close", fe)
                    off.set()
                    active.pop()
                    gaps += peers.pop().result(timeout=15)
                    if active:
                        wait_until(time.monotonic() + 1)
                wait_until(max(begin + period, time.monotonic() + 2))
            elapsed = time.monotonic() - first
        finally:
            for _, off in active:
                off.set()
            stop.set()
    gaps += sum(job.result() for job in peers)
    label = "2413/2431" if alternate else f"FE{switch}"
    if alternate:
        for offset, name in ((1, "2413"), (2, "2431")):
            runs = range(offset, cycles + 1, 2)
            print(f"{name} affected={sum(i in affected for i in runs)}/{len(runs)}")
    print(f"{label} {cycles} HTTP cycles in {elapsed:.1f}s ({60*cycles/elapsed:.1f}/min), "
          f"affected={len(affected - {0})}/{cycles} baseline_gap={0 in affected} client_gaps={gaps}")
    return int(gaps > 0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", nargs="?", default="192.168.1.3")
    parser.add_argument("--runs", type=int, default=20)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--alternate", action="store_true",
                      help="keep FE2/4 live, alternate 2413 and 2431, close in reverse")
    mode.add_argument("--rapid", type=int, choices=(1, 2, 3, 4), metavar="FE",
                        help="cycle one FE every ~6s while the other three stream")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    out = Path(tempfile.mkdtemp(prefix="axe-2413-"))
    print("Evidence:", out, flush=True)
    if args.rapid or args.alternate:
        os.environ["AXE_EVIDENCE"] = str(out)
        with (out / "client.log").open("w") as log, redirect_stdout(Tee(log)):
            try:
                return rapid(args.host, args.runs, args.rapid)
            except KeyboardInterrupt:
                print("Interrupted; incomplete run", flush=True)
                return 130
            except Exception as exc:
                print(f"STOP incomplete run: {exc}", flush=True)
                return 2
    affected = 0
    for i in range(1, args.runs + 1):
        folder = out / f"{i:02}"
        folder.mkdir()
        os.environ["AXE_EVIDENCE"] = str(folder)
        with (folder / "client.log").open("w") as log, redirect_stdout(Tee(log)):
            try:
                print(f"{i}/{args.runs} {args.host} idle 45s (standby not verified)", flush=True)
                time.sleep(45)
                gaps = trial(args.host)
            except KeyboardInterrupt:
                print("Interrupted; incomplete run", flush=True)
                return 130
            except Exception as exc:
                print(f"STOP incomplete run: {exc}", flush=True)
                return 2
            affected += int(gaps > 0)
            status = "GAP" if gaps else "PASS"
            print(f"{i}/{args.runs} {status} client_gaps={gaps} affected={affected}/{i}", flush=True)
    print(f"Clean: {args.runs-affected}/{args.runs}; evidence: {out}")
    return int(affected > 0)


if __name__ == "__main__":
    sys.exit(main())
