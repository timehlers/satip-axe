"""Check completed VDR recordings on the host without modifying the files."""
import argparse
from collections import Counter
from pathlib import Path

TS = 188
TRIPLE = {6: (255, 259), 8: (300, 310), 12: (511, 515)}


def check(directory, required=()):
    parts = sorted(directory.glob("[0-9][0-9][0-9][0-9][0-9].ts"))
    if not parts:
        raise ValueError(f"{directory}: no VDR segments")
    previous = {}
    payloads = Counter()
    errors = Counter()
    duplicates = 0
    print(directory)

    def issue(kind, detail):
        errors[kind] += 1
        if errors[kind] <= 5:
            print(f"  {part.name}:{offset} {kind} {detail}")

    for number, part in enumerate(parts, 1):
        size = part.stat().st_size
        if int(part.stem) != number or not size or size % TS:
            raise ValueError(f"{part}: expected {number:05}.ts, nonempty whole packets; bytes={size}")
        with part.open("rb") as stream:
            for offset in range(0, size, TS):
                p = stream.read(TS)
                if len(p) != TS or p[0] != 0x47:
                    raise ValueError(f"{part}:{offset}: short read or lost TS sync")
                pid = (p[1] & 31) << 8 | p[2]
                flags = p[3]
                afc = (flags >> 4) & 3
                cc = flags & 15
                if (p[1] & 128 or not afc or (afc == 2 and p[4] != 183)
                        or (afc == 3 and p[4] > 182)):
                    issue("invalid", f"PID={pid}")
                    previous.pop(pid, None)
                    continue
                if pid == 8191:
                    continue
                payload = afc & 1
                if payload:
                    payloads[pid] += 1
                    if flags & 192:
                        issue("scrambled", f"PID={pid}")
                old = previous.get(pid)
                if payload and old == p:
                    duplicates += 1
                    continue
                if afc & 2 and p[4] and p[5] & 128:
                    issue("discontinuity", f"PID={pid}")
                elif old is not None:
                    expected = (old[3] + payload) & 15
                    if cc != expected:
                        issue("gap", f"PID={pid} expected={expected} got={cc}")
                previous[pid] = p
        if part.stat().st_size != size:
            raise ValueError(f"{part}: recording changed during scan")
    if not payloads or set(required) - payloads.keys():
        raise ValueError(f"{directory}: no payload or missing PIDs {sorted(set(required)-payloads.keys())}")
    print(f"  segments={len(parts)} payloads={dict(sorted(payloads.items()))} "
          f"duplicates={duplicates} gaps={errors['gap']} discontinuities={errors['discontinuity']} "
          f"invalid={errors['invalid']} scrambled={errors['scrambled']}")
    return not errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recordings", nargs="*", type=Path, help="one or more .rec directories")
    parser.add_argument("--triple", nargs=2, metavar=("VIDEO", "START"),
                        help="video root and Triple timer epoch")
    args = parser.parse_args()
    if bool(args.triple) == bool(args.recordings):
        parser.error("choose .rec directories or --triple VIDEO START")
    jobs = [(path, ()) for path in args.recordings]
    if args.triple:
        root, start = args.triple
        if not start.isdecimal():
            parser.error("expected a numeric timer epoch")
        for channel, pids in TRIPLE.items():
            path = Path(root) / f"Triple-{channel}-{start}"
            found = list(path.glob("*.rec"))
            if len(found) != 1:
                parser.error(f"{path}: expected exactly one .rec directory")
            jobs.append((found[0], (0, *pids)))
    ok = True
    for path, required in jobs:
        try:
            ok &= check(path, required)
        except (OSError, ValueError) as exc:
            print(f"INVALID: {exc}")
            return 2
    print("PASS recorded TS continuity" if ok else "FAIL recorded TS")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
