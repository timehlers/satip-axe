"""Astra 19.2 E four-frontend tests. Run on a LAN host with Python 3."""
import argparse
from collections import deque
import os
from pathlib import Path
import subprocess
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from threading import Event


ARD = ("ARD", 11493, "h", 1019, 5101, 5102)
ZDF = ("ZDF", 11361, "h", 1011, 6110, 6120)
SAT3 = ("3sat", 11347, "v", 1010, 6510, 6520)
SPORT = ("SPORT1", 12480, "v", 33, 1023, 1024)
RTL = ("RTL", 12188, "h", 1089, 163, 104)


def stream(host, fe, station, ready, stop=None, hold=15):
    start = time.monotonic()
    print(f"FE{fe} {station[0]} starting", flush=True)
    try:
        return capture(host, fe, station, ready, stop, hold)
    except OSError as exc:
        phase = "streaming" if ready.is_set() else "startup"
        raise ValueError(f"FE{fe} {station[0]} {phase} +{time.monotonic()-start:.1f}s: {exc}") from exc


def capture(host, fe, station, ready, stop, hold, on_gap=None):
    name, freq, pol, tsid, video, audio = station
    tag = f"FE{fe} {name}"
    mode = ("dvbs2&mtype=8psk&sr=22000&fec=23" if freq < 11700
            else "dvbs&mtype=qpsk&sr=27500&fec=34")
    url = (f"http://{host}:8080/?src=1&fe={fe}&freq={freq}&pol={pol}"
           f"&msys={mode}&pids=0,{video},{audio}")
    counts = dict.fromkeys((0, video, audio), 0)
    last, cc = {}, {}
    gaps = 0
    recent = deque(maxlen=8)
    evidence = os.environ.get("AXE_EVIDENCE")
    previous_packet, repeated = {}, set()
    start = time.monotonic()
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with opener.open(url, timeout=10) as response:
        while stop is None or not stop.is_set():
            read_start = time.monotonic()
            buf = response.read(188 * 128)
            now = time.monotonic()
            if len(buf) != 188 * 128:
                raise ValueError(f"{tag}: short read")
            if evidence:
                recent.append(buf)
            for i in range(0, len(buf), 188):
                sync, hi, lo, flags = buf[i:i+4]
                pid = (hi & 31) * 256 + lo
                if sync != 71 or hi & 128 or not flags & 48:
                    raise ValueError(f"{tag}: invalid TS header")
                if pid not in counts or not flags & 16:
                    continue
                if flags & 192:
                    raise ValueError(f"{tag}: scrambled PID {pid}")
                pkt = buf[i:i+188]
                if flags & 32 and pkt[4] > 182:
                    raise ValueError(f"{tag}: invalid adaptation length")
                if previous_packet.get(pid) == pkt and pid not in repeated:
                    repeated.add(pid)
                    continue
                previous_packet[pid] = pkt
                repeated.discard(pid)
                disc = flags & 32 and pkt[4] and pkt[5] & 128
                if not disc and pid in cc and (cc[pid] + 1) % 16 != flags & 15:
                    gaps += 1
                    if on_gap is not None:
                        on_gap(fe, pid, now)
                    if gaps == 1 and evidence:
                        path = Path(evidence) / f"fe{fe}-{name}-{int(time.monotonic()*1e9)}.ts"
                        path.write_bytes(b"".join(recent))
                        print(f"{tag} {path.name} packet={(len(recent)-1)*128+i//188+1}", flush=True)
                    if gaps <= 5:
                        print(f"{tag} +{now-start:.1f}s CC gap PID {pid}", flush=True)
                cc[pid] = flags & 15
                if pid == 0:
                    if not hi & 64:
                        continue
                    j = i + 4
                    if flags & 32:
                        j += 1 + buf[j]
                    if j >= i + 188:
                        raise ValueError(f"{tag}: invalid adaptation length")
                    j += 1 + buf[j]
                    if j + 5 > i + 188 or buf[j] != 0:
                        raise ValueError(f"{tag}: bad PAT")
                    actual = int.from_bytes(buf[j+3:j+5], "big")
                    if actual != tsid:
                        raise ValueError(f"{tag}: TSID {actual}, expected {tsid}")
                counts[pid] += 1
                last[pid] = now
            if not ready.is_set():
                if now - start > 15:
                    raise TimeoutError(f"{tag}: startup {counts}")
                if min(counts.values()) >= 3:
                    ready.set()
                    since = now
                    print(f"{tag} TSID={tsid} live", flush=True)
            elif now - min(last.values()) > 3 or now - previous > 3:
                ages = ", ".join(f"{pid}:{now-last[pid]:.3f}s" for pid in counts)
                raise TimeoutError(
                    f"{tag}: stalled block_interval={now-previous:.3f}s "
                    f"http_read={now-read_start:.3f}s pid_age=[{ages}]")
            elif stop is None and now - since >= hold:
                break
            previous = now
    print(f"{tag}: packets={counts} gaps={gaps}", flush=True)
    return gaps


def snapshot(host):
    result = subprocess.run(
        ["ssh", "-nT", "-oBatchMode=yes", "-oConnectTimeout=5", "--",
         "root@" + host, "cat /proc/axe_sec /proc/axe_live"],
        stdout=subprocess.PIPE, universal_newlines=True, timeout=10)
    lines = result.stdout.splitlines()
    if result.returncode or len(lines) != 2 or "enabled=1 mode=direct " not in lines[0]:
        raise RuntimeError("Need SSH access and active direct mode")
    print(*lines, sep=" | ", flush=True)
    return dict(item.split("=", 1) for item in lines[0].split()), lines[1].split()


def wait_idle(host):
    deadline = time.monotonic() + 90
    while True:
        sec, live = snapshot(host)
        if (live[:3] == ["1", "0", "0"] and sec.get("volts") == "0,0,0,0"
                and sec.get("commanded") == sec.get("lock") == "0"):
            return
        if time.monotonic() >= deadline:
            raise RuntimeError("Inputs not idle after 90s; check for other viewers")
        time.sleep(5)


def run(host, fixed, switched, stations, hold=15, isolate=False, pause=2):
    stop = Event()
    peers = []
    gaps = 0
    with ThreadPoolExecutor(4) as pool:
        try:
            for fe, station in fixed:
                ready = Event()
                job = pool.submit(stream, host, fe, station, ready, stop)
                peers.append(job)
                while not ready.wait(0.2):
                    for peer in peers:
                        if peer.done():
                            peer.result()
                if isolate:
                    time.sleep(4)
                    snapshot(host)
                    if job.done():
                        job.result()
            for station in stations:
                job = pool.submit(stream, host, switched, station, Event(), None, hold)
                sample_at = time.monotonic() + 2
                progress = time.monotonic() + 60
                while not job.done():
                    if time.monotonic() >= progress:
                        print(f"FE{switched} {station[0]} still running", flush=True)
                        progress = time.monotonic() + 60
                    if isolate and time.monotonic() >= sample_at:
                        snapshot(host)
                        sample_at = time.monotonic() + 3
                    for peer in peers:
                        if peer.done():
                            peer.result()
                    time.sleep(0.2)
                gaps += job.result()
                time.sleep(pause)
        finally:
            stop.set()
            for peer in peers:
                error = peer.exception()
                if error:
                    print(f"Peer failure: {error}", flush=True)
        gaps += sum(peer.result() for peer in peers)
    if gaps:
        raise ValueError(f"{gaps} total CC gaps")


def diagnose(host, isolate=False, compare=False):
    failures = 0
    cases = (
        ("single", [], 1, ARD),
        ("single", [], 2, SAT3),
        ("single low", [], 3, ARD),
        ("single high", [], 3, SPORT),
        ("single", [], 4, RTL),
        ("pair H/H", [(1, ARD)], 2, ZDF),
        ("pair H/V", [(1, ARD)], 2, SAT3),
    )
    if compare:
        cases = (
            ("swapped V/H", [(1, SAT3)], 2, ARD),
            ("single vertical low", [], 3, SAT3),
            ("pair H/V", [(1, ARD)], 2, SAT3),
        )
    elif isolate:
        cases = cases[2:4] + cases[5:] + (
            ("reverse V/H", [(2, SAT3)], 1, ARD),
            ("cross-chip H/V", [(1, ARD)], 3, SAT3),
            ("pair high V/H", [(3, SPORT)], 4, RTL),
        )
    for label, fixed, fe, station in cases:
        if isolate:
            wait_idle(host)
        elif compare:
            # Stock firmware has no /proc/axe_sec to confirm power-off.
            print("Waiting 45s for idle tuners (not verified)", flush=True)
            time.sleep(45)
        print(f"--- {label}: FE{fe} {station[0]}", flush=True)
        try:
            run(host, fixed, fe, [station], hold=8, isolate=isolate)
            print("PASS", flush=True)
        except ValueError as exc:
            print(f"FAIL: {exc}", flush=True)
            failures += 1
        if not isolate and not compare:
            time.sleep(6)
    if failures:
        raise ValueError(f"{failures}/{len(cases)} diagnostic cases failed")


def stability(host):
    # Keep one viewer while a second opens and closes on the same FE.
    # Leave time for the sibling's adapter timeout between D sessions.
    print("--- C first, shared C, D close/reopen", flush=True)
    run(host, [(3, ARD)], 3, (ARD, ARD), hold=6)
    run(host, [(3, ARD)], 4, (ZDF, ZDF), hold=6, pause=45)
    print("--- C/D/B held, A switching", flush=True)
    run(host, [(3, ARD), (4, ZDF), (2, SAT3)], 1, (RTL, SPORT, RTL), hold=10)
    print("PASS shared client, sibling reopen and four frontend continuity")


def quattro(host):
    for fe in range(1, 5):
        peer = fe % 4 + 1
        # ZDF and ARD share HL but use different transponders.
        print(f"--- FE{peer} fixed ZDF, FE{fe} HH/VH/HL/VL", flush=True)
        run(host, [(peer, ZDF)], fe, (RTL, SPORT, ARD, SAT3), hold=6)
    run(host, [(1, ARD), (2, SAT3), (3, SPORT)], 4, (RTL, ZDF, RTL), hold=8)
    print("PASS 16 routes, shared HL, four simultaneous planes and peer continuity")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--stability", action="store_true", help="HTTP only: shared FE, sibling reopen and zapping")
    modes.add_argument("--soak", type=int, metavar="SECONDS", help="HTTP only: hold four streams together")
    modes.add_argument("--quattro", action="store_true", help="Exercise all 16 tuner/plane routes")
    modes.add_argument("--diagnose", action="store_true", help="Quick HTTP tests without waiting for power-off")
    modes.add_argument("--isolate", action="store_true", help="Wait for idle inputs via SSH and compare tuner pairs")
    modes.add_argument("--compare", action="store_true", help="HTTP only: swap polarizations and check FE3 on stock or USB firmware")
    args = parser.parse_args()
    if args.soak is not None and args.soak < 1:
        parser.error("--soak requires positive seconds")
    try:
        if args.stability:
            stability(args.host)
        elif args.soak:
            run(args.host, [(3, ARD), (4, ZDF), (2, SAT3)], 1, (RTL,), hold=args.soak)
            print(f"PASS four streams for {args.soak}s")
        elif args.quattro:
            quattro(args.host)
        elif args.diagnose or args.isolate or args.compare:
            diagnose(args.host, args.isolate, args.compare)
        else:
            run(args.host, [(1, ARD), (2, SAT3), (3, SPORT)], 4, (RTL, SAT3, ARD, SPORT, RTL))
            print("PASS four direct inputs, FE4 retunes and peer continuity")
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        raise SystemExit(f"FAIL: {error}")
