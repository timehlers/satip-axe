"""Host fixtures for the DMA and CPU sampling paths. No receiver needed."""
from pathlib import Path
import runpy
import subprocess
import tempfile

dma = runpy.run_path(str(Path(__file__).with_name("axe-dma-cpu.py")))
flow = "".join(f"adapter={a} dma_cc=1 fast=10 fallback=0 cc_packets=10 "
               f"cc_start_gaps=0 cc_gaps={a} cc_headers=0\n" for a in range(4))


def reject(sample, raw, expected):
    try:
        sample(raw, "Y")
    except ValueError as exc:
        assert expected in str(exc), exc
    else:
        raise AssertionError(expected)


with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root / "stat").write_text("cpu 10 0 10 80 0 0 0 0\n")
    (root / "axe_flow").write_text(flow)
    (root / "rotate_drain").write_text("N\n")
    for pid, name in enumerate(("axe-dvb-xp70", None, "minisatip"), 1):
        path = root / str(pid)
        path.mkdir()
        if name is None:
            # Simulate a process disappearing between expansion and open.
            (path / "stat").symlink_to(root / "gone")
        else:
            (path / "stat").write_text(f"{pid} ({name}) S " + "0 " * 10 + "4 5\n")
    for key in ("DMA_STATS", "STATS"):
        cmd = dma[key].replace("/proc/", tmp + "/").replace(
            "/sys/module/idl4k_nim/parameters/", tmp + "/")
        raw = subprocess.check_output(["sh", "-c", cmd], text=True)
        assert "rotate_drain=N" in raw
        assert dma["dma_snapshot"](raw, "Y")["cc_gaps3"] == 3
        if key == "DMA_STATS":
            assert "(minisatip)" not in raw
        else:
            counters = dma["snapshot"](raw, "Y")
            assert counters["minisatip"] == 9 and counters["axe-dvb-xp70_pid"] == 1
            reject(dma["snapshot"], raw.replace("(minisatip)", "(gone)"), "minisatip")
            reject(dma["snapshot"], raw + "(axe-dvb-xp70) 4 5 6\n", "axe-dvb-xp70")

reject(dma["dma_snapshot"], flow.split("adapter=3")[0], "missing adapter")
reject(dma["dma_snapshot"], flow.replace("dma_cc=1", "dma_cc=0"), "unexpected dma_cc")
reject(dma["dma_snapshot"], flow.replace("cc_gaps=3", ""), "missing cc_gaps")
print("PASS DMA-only samples, vanished PID, CPU process checks and incomplete flow")
