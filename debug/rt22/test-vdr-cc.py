import subprocess
import sys
import tempfile
from pathlib import Path


def packet(pid, cc, flags=16, extra=b""):
    return (bytes([71, pid >> 8, pid & 255, flags | cc]) + extra).ljust(188, b"\0")


with tempfile.TemporaryDirectory() as tmp:
    def run(status, text):
        result = subprocess.run([sys.executable, Path(__file__).with_name("vdr-cc.py"),
                                 "--triple", tmp, "123"], capture_output=True, text=True)
        assert result.returncode == status and text in result.stdout, result

    for ch, video, audio in [(6, 255, 259), (8, 300, 310), (12, 511, 515)]:
        rec = Path(tmp) / f"Triple-{ch}-123" / "test.rec"
        rec.mkdir(parents=True)
        first = packet(0, 7) + packet(video, 15) + packet(audio, 5)
        (rec / "00001.ts").write_bytes(first)
        second = rec / "00002.ts"
        second.write_bytes(packet(video, 15, 32, bytes([183])) +
                           packet(video, 0) * 2 + packet(audio, 6))
    run(0, "duplicates=1 gaps=0")
    second.write_bytes(packet(video, 2))
    run(1, "00002.ts:0 gap PID=511 expected=0 got=2")
    second.write_bytes(packet(video, 2, 48, bytes([1, 128])))
    run(1, "gaps=0 discontinuities=1")
    second.write_bytes(packet(audio, 6, 144))
    run(1, "scrambled=1")
    second.write_bytes(packet(audio, 6, 48, bytes([183])))
    run(1, "invalid=1")
    second.write_bytes(b"x")
    run(2, "whole packets")
    second.write_bytes(packet(video, 0))
    second.rename(rec / "00003.ts")
    run(2, "expected 00002.ts")
    (rec / "00003.ts").unlink()
    (rec / "00001.ts").write_bytes(first[:-188])
    run(2, "missing PIDs [515]")
    print("PASS triple, rollover, duplicates, adaptation, segment gap, flags and incomplete input")
