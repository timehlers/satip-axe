"""Host-side Astra 19.2 E load steps for an external power meter."""
import argparse
import json
import math
import select
import subprocess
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
        self.fe = fe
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
                        raise ValueError("Stream ended")
                    now = time.monotonic()
                    for i in range(0, len(buf), 188):
                        sync, hi, lo, flags = buf[i:i+4]
                        if sync != 71:
                            raise ValueError("Lost TS sync")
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
                                raise ValueError("Wrong transponder")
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
            raise RuntimeError(f"{stream.tag}: PAT, video or audio stalled")


def reading(streams):
    print("Reading in W or Enter to continue: ", end="", flush=True)
    while True:
        check(streams)
        if not select.select([sys.stdin], [], [], 0.25)[0]:
            continue
        line = sys.stdin.readline()
        if not line:
            raise RuntimeError("Input closed")
        value = line.strip().replace(",", ".")
        if not value:
            return "-"
        try:
            if math.isfinite(float(value)) and float(value) >= 0:
                return value
        except ValueError:
            pass
        print("Enter a number in watts or press Enter: ", end="", flush=True)


def steps(value):
    result = []
    for step in value.upper().split(","):
        if step == "0":
            result.append(())
        elif step and set(step) <= set("ABCD") and len(set(step)) == len(step):
            result.append(tuple("ABCD".index(c) + 1 for c in step))
        else:
            raise argparse.ArgumentTypeError("Expected a sequence such as 0,D,DC,C,0")
    return result


def driver_state(host):
    cmd = ("cd /sys/module/idl4k_nim/parameters && "
           "cat open_mask standby standby_fault /proc/axe_sec /proc/axe_tune")
    try:
        lines = subprocess.check_output(
            ["ssh", "-nx", "-oBatchMode=yes", "root@" + host, cmd],
            timeout=10, text=True).splitlines()
        opened, standby, fault, sec, *rows = lines
        fields = dict(item.split("=", 1) for item in sec.split())
        masks = {int(row.split()[0]): int(row.split()[4]) for row in rows}
        if masks[0] != masks[1] or masks[2] != masks[3]:
            raise ValueError("Inconsistent chip masks")
        active = masks[0] | (masks[2] << 2)
        lock = int(fields["lock"], 16)
        volts = fields["volts"]
        connector = int(fields.get("input", "1"))
        if not 1 <= connector <= 4:
            raise ValueError("Invalid SCR input")
        opened = int(opened)
    except (OSError, subprocess.SubprocessError, KeyError, ValueError, IndexError) as exc:
        raise RuntimeError(f"Cannot read driver status: {exc}") from exc
    if fault != "N" or fields.get("rc") != "0":
        raise RuntimeError(f"Standby fault={fault}, SEC: {sec}")
    return opened, active, lock, standby, volts, connector


def session_counts(host):
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(f"http://{host}:8080/state.json", timeout=5) as response:
            counts = json.load(response)["ad_sidcount"]
        return tuple(int(counts[i]) for i in range(4))
    except (OSError, ValueError, TypeError, KeyError, IndexError) as exc:
        raise RuntimeError(f"Cannot read minisatip ad_sidcount: {exc}") from exc


def scr_match(wanted, state, sessions):
    opened, active, lock, standby, volts, connector = state
    if sessions != tuple((wanted >> i) & 1 for i in range(4)):
        return False
    if not wanted:
        return state[:5] == (0, 0, 0, "Y", "0")
    # The shared master may still be tuned after its last client left.
    master = 1 << (connector - 1)
    return (wanted & lock == wanted and lock & ~active == 0
            and active & ~opened == 0 and opened & ~(wanted | master) == 0
            and standby == "N" and volts == "13")


def wait_driver(host, streams, start, expected=None):
    wanted = sum(1 << (s.fe - 1) for s in streams)
    previous = None
    while True:
        check(streams)
        state = driver_state(host)
        opened, active, lock, standby, volts, connector = state
        sessions = session_counts(host)
        elapsed = time.monotonic() - start
        print(f"+{elapsed:.1f}s open={opened:x} active={active:x} lock={lock:x} "
              f"standby={standby} volts={volts} LNB{connector} clients={sessions}", flush=True)
        match = scr_match(wanted, state, sessions)
        if match and state == (expected if expected is not None else previous):
            return state
        previous = state if match else None
        if expected is not None or elapsed >= 150:
            raise RuntimeError(f"Unexpected SCR state for measurement, target={wanted:x}")
        time.sleep(3)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("host", help="Receiver IP address")
    parser.add_argument("--wait-scr", action="store_true",
                        help="Wait for SCR tuner and standby state via SSH")
    parser.add_argument("--steps", type=steps, default="0,A,AB,ABCD",
                        help="Frontend sequence in startup order, e.g. 0,D,DC,C,0")
    parser.add_argument("--settle", type=int, default=30, help="Settling time in seconds")
    parser.add_argument("--seconds", type=int, default=60, help="Measurement duration in seconds")
    args = parser.parse_args()
    if args.settle < 0 or args.seconds < 1:
        parser.error("--settle >= 0, --seconds >= 1")
    streams = []
    results = []
    print("Stop other clients. Verify idle and tuner standby before measuring.")
    try:
        for selected in args.steps:
            transition = time.monotonic()
            label = "".join("ABCD"[i-1] for i in sorted(selected)) or "-"
            check(streams)
            for stream in streams.copy():
                if stream.fe in selected:
                    continue
                print(f"Stopping {stream.tag}", flush=True)
                stream.stop_event.set()
                stream.join(timeout=13)
                if stream.is_alive():
                    raise RuntimeError(f"{stream.tag}: Stop failed")
                streams.remove(stream)
            for fe in selected:
                if any(s.fe == fe for s in streams):
                    continue
                stream = Stream(args.host, fe, Event())
                streams.append(stream)
                print(f"Starting {stream.tag} ...", flush=True)
                stream.start()
                deadline = time.monotonic() + 20
                while not stream.ready.wait(0.25):
                    check(streams)
                    if time.monotonic() > deadline:
                        raise RuntimeError(f"{stream.tag}: Incomplete stream")
            if args.wait_scr:
                state = wait_driver(args.host, streams, transition)
                connector = state[5]
                if connector not in selected and state[1] & (1 << (connector - 1)):
                    label += f" (+{'ABCD'[connector-1]} active without a client)"
            print(f"\n{len(streams)} Streams ({label}): allow {args.settle} s to settle", flush=True)
            deadline = time.monotonic() + args.settle
            while time.monotonic() < deadline:
                check(streams)
                time.sleep(0.2)
            check(streams)
            print(f"Measure NOW for {args.seconds} s", flush=True)
            start = time.monotonic()
            before = sum(s.total for s in streams)
            while time.monotonic() - start < args.seconds:
                check(streams)
                time.sleep(0.2)
            check(streams)
            rate = (sum(s.total for s in streams)-before)*8e-6/(time.monotonic()-start)
            print(f"Measurement complete: {rate:.2f} Mbit/s TS. Load remains active until you press Enter.")
            watts = reading(streams)
            if args.wait_scr:
                wait_driver(args.host, streams, transition, expected=state)
            results.append((label, len(streams), watts, rate))
    finally:
        for stream in streams:
            stream.stop_event.set()
        for stream in streams:
            stream.join(timeout=1)
        print(f"\n{args.host}   Streams   Watt   TS Mbit/s   FE")
        for label, count, watts, rate in results:
            print(f"{count:20d} {watts:>7} {rate:9.2f}   {label}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        sys.exit("Interrupted")
    except RuntimeError as error:
        sys.exit(f"Measurement aborted: {error}")
