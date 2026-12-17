"""Host-side Astra 19.2 E load steps for an external power meter."""
import argparse
import math
import select
import sys
import time
import urllib.request
from threading import Event, Thread


# One transponder per frontend, matching the SCR soak test.
CHANNELS = [
    ("ARD", 11493, "h", 1019, 5100, 5101, 5102),
    ("ZDF", 11361, "h", 1011, 6100, 6110, 6120),
    ("3sat", 11347, "v", 1010, 6500, 6510, 6520),
    ("tagesschau24", 11052, "h", 1039, 5400, 5401, 5402),
]


class Stream(Thread):
    def __init__(self, host, fe, stop):
        super().__init__(daemon=True)
        name, freq, pol, self.tsid, pmt, video, audio = CHANNELS[fe-1]
        self.tag = f"FE{fe} {name}"
        self.url = (f"http://{host}:8080/?src=1&fe={fe}&freq={freq}&pol={pol}"
                    f"&msys=dvbs2&mtype=8psk&sr=22000&fec=23&pids=0,{pmt},{video},{audio}")
        self.stop_event = stop
        self.last = dict.fromkeys((0, video, audio), 0)
        self.total = 0
        self.ready = Event()
        self.error = None

    def run(self):
        try:
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            with opener.open(self.url, timeout=12) as response:
                while not self.stop_event.is_set():
                    buf = response.read(188 * 128)
                    if len(buf) != 188 * 128:
                        raise ValueError("Stream beendet")
                    now = time.monotonic()
                    for i in range(0, len(buf), 188):
                        sync, hi, lo, flags = buf[i:i+4]
                        if sync != 71:
                            raise ValueError("TS-Sync verloren")
                        pid = (hi & 31) * 256 + lo
                        if pid not in self.last or not flags & 16 or hi & 128:
                            continue
                        if pid == 0:
                            if not hi & 64:
                                continue
                            j = i + 4
                            if flags & 32:
                                j += 1 + buf[j]
                            if j >= i + 188:
                                continue
                            j += 1 + buf[j]
                            if j + 5 > i + 188 or buf[j] != 0:
                                continue
                            if int.from_bytes(buf[j+3:j+5], "big") != self.tsid:
                                raise ValueError("Falscher Transponder")
                        self.last[pid] = now
                    self.total += len(buf)
                    if not self.ready.is_set() and min(self.last.values()) > 0:
                        self.ready.set()
        except Exception as exc:
            self.error = str(exc) or type(exc).__name__


def check(streams):
    for stream in streams:
        if stream.error:
            raise RuntimeError(f"{stream.tag}: {stream.error}")
        if stream.ready.is_set() and time.monotonic() - min(stream.last.values()) > 5:
            raise RuntimeError(f"{stream.tag}: PAT, Video oder Audio steht")


def reading(streams):
    print("Messwert in W oder Enter zum Weitergehen: ", end="", flush=True)
    while True:
        check(streams)
        if not select.select([sys.stdin], [], [], 0.25)[0]:
            continue
        line = sys.stdin.readline()
        if not line:
            raise RuntimeError("Eingabe geschlossen")
        value = line.strip().replace(",", ".")
        if not value:
            return "-"
        try:
            if math.isfinite(float(value)) and float(value) >= 0:
                return value
        except ValueError:
            pass
        print("Bitte Watt als Zahl oder Enter: ", end="", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="IP der AXE-Box")
    parser.add_argument("--settle", type=int, default=30, help="Beruhigungszeit in s")
    parser.add_argument("--seconds", type=int, default=60, help="Messdauer in s")
    args = parser.parse_args()
    if args.settle < 0 or args.seconds < 1:
        parser.error("--settle >= 0, --seconds >= 1")
    stop = Event()
    streams = []
    results = []
    print("Andere Clients stoppen. Leerlauf und schlafende Tuner selbst prüfen.")
    try:
        for count in (0, 1, 2, 4):
            while len(streams) < count:
                stream = Stream(args.host, len(streams)+1, stop)
                streams.append(stream)
                print(f"Starte {stream.tag} ...", flush=True)
                stream.start()
                deadline = time.monotonic() + 20
                while not stream.ready.wait(0.25):
                    check(streams)
                    if time.monotonic() > deadline:
                        raise RuntimeError(f"{stream.tag}: kein vollständiger Stream")
            print(f"\n{count} Streams: {args.settle} s stabilisieren", flush=True)
            deadline = time.monotonic() + args.settle
            while time.monotonic() < deadline:
                check(streams)
                time.sleep(0.2)
            check(streams)
            print(f"JETZT {args.seconds} s messen", flush=True)
            start = time.monotonic()
            before = sum(s.total for s in streams)
            while time.monotonic() - start < args.seconds:
                check(streams)
                time.sleep(0.2)
            check(streams)
            rate = (sum(s.total for s in streams)-before)*8e-6/(time.monotonic()-start)
            print(f"Messende: {rate:.2f} Mbit/s TS. Last bleibt bis Enter aktiv.")
            results.append((count, reading(streams), rate))
    finally:
        stop.set()
        for stream in streams:
            stream.join(timeout=1)
        print(f"\n{args.host}   Streams   Watt   TS Mbit/s")
        for count, watts, rate in results:
            print(f"{count:20d} {watts:>7} {rate:9.2f}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("Abgebrochen")
    except RuntimeError as error:
        sys.exit(f"Messung abgebrochen: {error}")
