#!/usr/bin/env python3
"""HTTP-only cold boot comparison. No SSH or driver changes."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import runpy
import tempfile
from threading import Event
import time

quad = runpy.run_path(str(Path(__file__).with_name("axe-direct-quad.py")))


def trial(host, swap, interval=19.5):
    stop = Event()
    jobs = []
    start = time.monotonic()
    with ThreadPoolExecutor(4) as pool:
        try:
            for fe, name in [(2, "ZDF" if swap else "SAT3"), (1, "RTL"),
                             (3, "ARD"), (4, "SAT3" if swap else "ZDF")]:
                ready = Event()
                print(f"+{time.monotonic()-start:.1f}s adding FE{fe}", flush=True)
                end = time.monotonic() + interval
                jobs.append(pool.submit(quad["stream"], host, fe, quad[name], ready, stop))
                while time.monotonic() < end:
                    for job in jobs:
                        if job.done():
                            job.result()
                            raise ValueError("stream ended early")
                    time.sleep(min(0.2, max(0, end - time.monotonic())))
                if not ready.is_set():
                    raise ValueError(f"FE{fe} did not become ready")
        finally:
            stop.set()
    return sum(job.result() for job in jobs)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    args = parser.parse_args()
    os.environ["AXE_EVIDENCE"] = tempfile.mkdtemp(prefix="axe-2134-http-")
    print("Evidence:", os.environ["AXE_EVIDENCE"], flush=True)
    failed = 0
    for i in range(6):
        if i:
            print("Idle 45s; hardware standby not verified", flush=True)
            time.sleep(45)
        print(f"{i+1}/6 swap_zdf={bool(i % 2)}", flush=True)
        gaps = trial(args.host, i % 2)
        failed += bool(gaps)
        print("FAIL" if gaps else "PASS", f"client_gaps={gaps}", flush=True)
    print(f"Clean: {6-failed}/6")
    raise SystemExit(int(bool(failed)))
