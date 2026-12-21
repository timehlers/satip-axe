#!/usr/bin/env python3
"""RC16/RC20 .13: compare FE1 DMA counters with client CC after SCR standby."""
import argparse
import json
import re
import runpy
import subprocess
import tempfile
from pathlib import Path

suite = runpy.run_path(str(Path(__file__).with_name("axe-acceptance.py")))
series = suite["SERIES"]
param = "/sys/module/idl4k_nim/parameters/dma_cc"
keys = ("cc_packets", "cc_start_gaps", "cc_gaps", "cc_headers")


def snapshot(box, label, mode="Y"):
    raw = box.remote(suite["SAMPLE"])
    (box.out / label).write_text(raw)
    sample = suite["parse"](raw)
    suite["validate"](sample, box.base)
    rows = [dict(x.split("=") for x in line.split()) for line in raw.splitlines()
            if line.startswith("adapter=")]
    if any(row["dma_cc"] != ("1" if mode == "Y" else "0") for row in rows):
        raise ValueError("unexpected DMA monitoring mode")
    if label.endswith(".before") and not suite["idle"](sample):
        raise ValueError("standby lost before capture")
    if any(int(row["adapter"]) and int(row["drained"]) != box.peers[row["adapter"]]
           for row in rows):
        raise ValueError("other frontend traffic detected")
    return {int(row["adapter"]): [int(row[k]) for k in keys] for row in rows}


def trial(box, i):
    prefix = f"{i:03}"
    before = snapshot(box, prefix + ".before")
    path = box.out / (prefix + ".ts")
    error = None
    try:
        result = series["capture"](f"http://{box.host}:8080/?{series['QUERY']}", path, 20)
    except (series["Gap"], ValueError, OSError) as exc:
        error = str(exc)
        print("Client:", error, flush=True)
    after = snapshot(box, prefix + ".after")
    packets, startup, gaps, headers = [a-b for a, b in zip(after[0], before[0])]
    print(f"FE1 DMA packets={packets} startup={startup} gaps={gaps} headers={headers}")
    if (error is not None or packets <= 0 or startup < 0 or gaps or headers
            or any(after[j] != before[j] for j in (1, 2, 3))):
        (box.out / (prefix + ".kernel")).write_text(box.remote("dmesg | tail -120"))
        raise ValueError(f"anomaly or incomplete DMA coverage; see {prefix}.before/.after and {path}")
    path.unlink()
    print("PASS", result, flush=True)


def compare(box, guard, runs):
    counts = {"N": 0, "Y": 0}
    affected = counts.copy()
    for i in range(runs):
        mode = "NYYN"[i % 4]
        prefix = f"{i+1:03}-{mode}"
        box.phase = f"{i+1}/{runs} dma_cc={mode}"
        print(box.phase, "waiting for standby", flush=True)
        box.wait_idle()
        box.remote(guard + f"echo {mode} > {param}\ngrep -qx {mode} {param}")
        before = snapshot(box, prefix + ".before", mode)
        path = box.out / (prefix + ".ts")
        gaps = []
        print(f"Standby verified; ARD {box.band} 20s", flush=True)
        result = series["capture"](f"http://{box.host}:8080/?{series['QUERY']}", path, 20, gaps)
        after = snapshot(box, prefix + ".after", mode)
        diff = [a-b for a, b in zip(after[0], before[0])]
        packets, startup, lost, headers = diff
        if min(diff) < 0 or (mode == "Y" and not packets) or (mode == "N" and any(diff)):
            raise ValueError(f"invalid DMA counters: {diff}")
        dma = dict(zip(keys, diff)) if mode == "Y" else None
        with (box.out / "results.jsonl").open("a") as log:
            print(json.dumps(dict(run=i+1, mode=mode, client=result, gaps=gaps, dma=dma)), file=log)
        counts[mode] += 1
        affected[mode] += bool(gaps)
        print(result, f"client_gaps={len(gaps)}", dma or "DMA off")
        if gaps or lost or headers:
            print("Anomaly:", gaps[:3], "retained", path, flush=True)
            (box.out / (prefix + ".kernel")).write_text(box.remote("dmesg | tail -120"))
        else:
            path.unlink()
        print("Client affected:", " ".join(
            f"{m}={affected[m]}/{counts[m]}" for m in counts), flush=True)
    box.wait_idle()
    print("Comparison complete; standby verified")


def scr_band(slots, log):
    mappings = re.findall(r"(?:^|\s)-u\s+(\S+)", log)
    if slots not in ("0,1,2,3", "4,1,2,3") or not mappings:
        raise ValueError("expected FE1 slot 0 or 4 and peer slots 1,2,3 with minisatip -u")
    slot = slots[0]
    pattern = ",".join(f"{i}:{n}-([0-9]+)" for i, n in enumerate(slots.split(",")))
    match = re.fullmatch(pattern, mappings[-1])
    if not match or (slot == "4" and match.groups() != ("1175", "1025", "1075", "1125")):
        raise ValueError(f"unexpected SCR mapping for slots {slots}: {mappings[-1]}")
    return f"UB{int(slot)+1} ({match[1]} MHz)"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=40)
    parser.add_argument("--quad-first", action="store_true",
                        help="run four streams for 540s with DMA monitoring off before the ARD series")
    parser.add_argument("--ab", action="store_true", help="compare N/Y/Y/N; --runs counts all starts")
    args = parser.parse_args()
    if not 1 <= args.runs <= 100:
        parser.error("use 1..100 starts")
    if args.ab and args.runs % 4:
        parser.error("--ab needs a multiple of four starts")
    out = Path(tempfile.mkdtemp(prefix="axe-ard-dma-"))
    print("Evidence:", out, flush=True)
    box = suite["Suite"]("192.168.1.13", out)
    s = box.sample()
    if (s["version"] not in ("100-rc16-21504", "100-rc20-21504", "100-21504") or
            (s["profile"], s.get("input"), s["idle_pm"]) != ("SCR", "1", "Y")):
        raise ValueError("need RC16 or RC20 or build 100 SCR on input 1 with idle PM")
    box.band = scr_band(s.get("slots"), box.remote("cat /var/run/axe-satip/mini.log"))
    box.wait_idle()
    boot = box.remote("cat /proc/sys/kernel/random/boot_id").strip()
    guard = f'set -e\ntest "$(cat /proc/sys/kernel/random/boot_id)" = "{boot}"\n'
    if box.remote("cat " + param).strip() != "N":
        raise ValueError("expected dma_cc=N")
    if args.quad_first:
        print("Four streams for 540s with dma_cc=N; then standby", flush=True)
        box.run(argparse.Namespace(soak_only=True, soak=540))
        box.remote(guard + f"grep -qx N {param}")
        print("Quad PASS; standby verified", flush=True)
    # Peers have legitimately drained packets during the quad phase.
    box.peers = {}
    for line in box.remote("cat /proc/axe_flow").splitlines():
        if line.startswith("adapter="):
            row = dict(x.split("=") for x in line.split())
            box.peers[row["adapter"]] = int(row["drained"])
    try:
        if args.ab:
            return compare(box, guard, args.runs)
        box.remote(guard + f"echo Y > {param}\ngrep -qx Y {param}")
        for i in range(1, args.runs + 1):
            box.phase = f"ARD {i}/{args.runs}"
            print(box.phase, "waiting for standby", flush=True)
            box.wait_idle()
            print(f"Standby verified; ARD {box.band} 20s", flush=True)
            trial(box, i)
        box.wait_idle()
        print(f"PASS {args.runs} ARD starts; standby verified")
    finally:
        try:
            box.remote(guard + f"echo N > {param}\ngrep -qx N {param}")
            print("dma_cc=N restored")
        except (OSError, subprocess.SubprocessError):
            print("Restore NOT confirmed; check", param)
            raise


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        raise SystemExit(f"STOP: {exc}")
