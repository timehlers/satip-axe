"""Astra 19.2 E direct-input test. Run on a LAN host with Python 3."""
import argparse
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from threading import Event


ARD = ("ARD", 11493, "h", 1019, 5101, 5102)
SAT3 = ("3sat", 11347, "v", 1010, 6510, 6520)
SPORT = ("SPORT1", 12480, "v", 33, 1023, 1024)
RTL = ("RTL", 12188, "h", 1089, 163, 104)


def stream(host, fe, station, ready, stop=None):
    name, freq, pol, tsid, video, audio = station
    tag = f"FE{fe} {name}"
    mode = ("dvbs2&mtype=8psk&sr=22000&fec=23" if freq < 11700
            else "dvbs&mtype=qpsk&sr=27500&fec=34")
    url = (f"http://{host}:8080/?src=1&fe={fe}&freq={freq}&pol={pol}"
           f"&msys={mode}&pids=0,{video},{audio}")
    counts = dict.fromkeys((0, video, audio), 0)
    last, cc = {}, {}
    gaps = 0
    start = time.monotonic()
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with opener.open(url, timeout=10) as response:
        while stop is None or not stop.is_set():
            buf = response.read(188 * 128)
            now = time.monotonic()
            if len(buf) != 188 * 128:
                raise ValueError(f"{tag}: short read")
            for i in range(0, len(buf), 188):
                sync, hi, lo, flags = buf[i:i+4]
                pid = (hi & 31) * 256 + lo
                if sync != 71 or hi & 128 or not flags & 48:
                    raise ValueError(f"{tag}: invalid TS header")
                if pid not in counts or not flags & 16:
                    continue
                if flags & 192:
                    raise ValueError(f"{tag}: scrambled PID {pid}")
                if pid in cc and (cc[pid] + 1) % 16 != flags & 15:
                    gaps += 1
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
                raise TimeoutError(f"{tag}: stalled")
            elif stop is None and now - since >= 15:
                break
            previous = now
    print(f"{tag}: packets={counts} gaps={gaps}", flush=True)
    return gaps


def main(host):
    stop = Event()
    peers = []
    gaps = 0
    with ThreadPoolExecutor(4) as pool:
        try:
            for fe, station in enumerate((ARD, SAT3, SPORT), 1):
                ready = Event()
                job = pool.submit(stream, host, fe, station, ready, stop)
                peers.append(job)
                while not ready.wait(0.2):
                    if job.done():
                        job.result()
            for station in (RTL, SAT3, ARD, SPORT, RTL):
                job = pool.submit(stream, host, 4, station, Event())
                while not job.done():
                    for peer in peers:
                        if peer.done():
                            peer.result()
                    time.sleep(0.2)
                gaps += job.result()
                time.sleep(2)
        finally:
            stop.set()
        gaps += sum(peer.result() for peer in peers)
    if gaps:
        raise ValueError(f"{gaps} total CC gaps")
    print("PASS four direct inputs, FE4 retunes and peer continuity")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host")
    try:
        main(parser.parse_args().host)
    except (OSError, ValueError) as error:
        raise SystemExit(f"FAIL: {error}")
