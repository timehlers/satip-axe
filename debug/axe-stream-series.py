#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host-only ARD HD continuity test via minisatip HTTP. No box administration."""
import argparse
from collections import Counter
from pathlib import Path
import subprocess
import sys
import tempfile
import time


PIDS = (0, 5100, 5101, 5102)
QUERY = ("src=1&msys=dvbs2&mtype=8psk&sr=22000&fec=23"
         "&fe=1&freq=11493&pol=h&pids=0,5100,5101,5102")


class Gap(Exception):
    pass


class Check:
    def __init__(self, gaps=None):
        self.gaps = gaps
        self.last = {}
        self.duplicate = set()
        self.count = Counter()
        self.seen = {}
        self.pat = False
        self.n = 0

    def packet(self, ts, elapsed):
        self.n += 1
        pid = ((ts[1] & 31) << 8) | ts[2]
        where = f"packet={self.n} pid={pid:04x} +{elapsed:.3f}s"
        if ts[0] != 0x47:
            raise ValueError(f"sync error {where}")
        if pid == 8191:
            return
        afc = (ts[3] >> 4) & 3
        if (ts[1] & 128 or ts[3] & 192 or not afc or
                (afc == 2 and ts[4] != 183) or (afc == 3 and ts[4] > 182)):
            raise ValueError(f"invalid or scrambled TS {where}")
        # Match axe-ts-continuity.h: one exact repeat, adaptation and discontinuity.
        prev = self.last.get(pid)
        if afc & 1 and prev == ts and pid not in self.duplicate:
            self.duplicate.add(pid)
            return
        disc = afc & 2 and ts[4] and ts[5] & 128
        if prev and not disc:
            old, cc = prev[3] & 15, ts[3] & 15
            if cc != (old + (afc & 1)) % 16:
                detail = f"{where} cc={old}->{cc}"
                if self.gaps is None:
                    raise Gap(detail)
                self.gaps.append(detail)
        self.last[pid] = ts
        self.duplicate.discard(pid)
        if not afc & 1:
            return
        self.count[pid] += 1
        self.seen[pid] = elapsed
        if pid == 0 and ts[1] & 64:
            pos = 4 if afc == 1 else 5 + ts[4]
            pos += 1 + ts[pos]
            if pos + 5 > 188 or ts[pos] != 0:
                raise ValueError(f"invalid PAT {where}")
            tsid = int.from_bytes(ts[pos+3:pos+5], "big")
            if tsid != 1019:
                raise ValueError(f"TSID={tsid}, expected 1019 {where}")
            self.pat = True


def capture(url, path, seconds, gaps=None):
    check = Check(gaps)
    buf = b""
    start = time.monotonic()
    # curl's total timeout also bounds a silent server or stalled connection.
    cmd = ["curl", "-q", "--noproxy", "*", "-fsS", "--connect-timeout", "5",
           "--max-time", str(seconds), url]
    with path.open("wb") as file, path.with_suffix(".curl").open("wb") as err:
        with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=err) as proc:
            try:
                while True:
                    chunk = proc.stdout.read1(65536)
                    if not chunk:
                        break
                    elapsed = time.monotonic() - start
                    file.write(chunk)
                    buf += chunk
                    end = len(buf) // 188 * 188
                    for i in range(0, end, 188):
                        check.packet(buf[i:i+188], elapsed)
                    buf = buf[end:]
                rc = proc.wait()
            finally:
                if proc.poll() is None:
                    proc.kill()
    if rc != 28:
        raise ValueError(f"early end or HTTP failure: curl rc={rc}, see {err.name}")
    for pid in PIDS:
        if check.count[pid] < 2 or check.seen[pid] < seconds - 3:
            raise ValueError(f"missing or stalled PID {pid:04x}: {check.count[pid]} packets")
    if not check.pat:
        raise ValueError("missing PAT")
    return f"TSID=1019 packets={check.n} trailing_bytes={len(buf)}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", nargs="?", default="192.168.1.13")
    parser.add_argument("--port", type=int, default=8080)
    parser.add_argument("--runs", type=int, default=40)
    parser.add_argument("--idle", type=int, default=45)
    parser.add_argument("--seconds", type=int, default=20)
    args = parser.parse_args()
    if args.runs < 1 or args.idle < 0 or args.seconds < 4 or not 1 <= args.port <= 65535:
        parser.error("invalid runs, idle, seconds (minimum 4) or port")
    url = f"http://{args.host}:{args.port}/?{QUERY}"
    out = Path(tempfile.mkdtemp(prefix="axe-stream-"))
    print(f"Evidence: {out}", flush=True)

    def log(line):
        print(line, flush=True)
        with (out / "summary").open("a") as summary:
            print(line, file=summary)

    log(url)
    for i in range(1, args.runs + 1):
        tag = f"{i}/{args.runs}"
        path = out / f"ard-{i:02d}.ts"
        log(f"{tag} idle {args.idle}s (standby not verified)")
        time.sleep(args.idle)
        log(f"{tag} FE1 ARD {args.seconds}s")
        try:
            result = capture(url, path, args.seconds)
        except Gap as exc:
            log(f"{tag} GAP {exc} retained {path}")
            return 1
        except (OSError, ValueError) as exc:
            log(f"{tag} FAIL {exc} evidence {out}")
            return 2
        log(f"{tag} PASS {result}")
        path.unlink()
        path.with_suffix(".curl").unlink()
    return 0


if __name__ == "__main__":
    sys.exit(main())
