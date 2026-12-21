"""Inspect a one-based axe-ts-check packet number without loading the capture."""
import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path)
    parser.add_argument("packet", type=int)
    args = parser.parse_args()
    n = args.packet
    with args.file.open("rb") as stream:
        def packet(index):
            stream.seek((index - 1) * 188)
            data = stream.read(188)
            if len(data) != 188 or data[0] != 71:
                parser.error(f"invalid TS packet {index}")
            return data

        if n < 2:
            parser.error("need a packet with a predecessor")
        current = packet(n)
        pid = int.from_bytes(current[1:3], "big") & 8191
        for i in range(n - 1, max(0, n - 100001), -1):
            prev = packet(i)
            if int.from_bytes(prev[1:3], "big") & 8191 == pid:
                break
        else:
            parser.error("no previous packet for this PID within 100000 packets")
        a, b = prev[3] & 15, current[3] & 15
        afc = (current[3] >> 4) & 3
        disc = bool(afc & 2 and current[4] and current[5] & 128)
        print(f"pid={pid:04x} packet={i}->{n} cc={a}->{b} "
              f"delta_mod16={(b-a-(afc & 1)) % 16} disc={int(disc)} "
              f"identical={int(prev == current)} tei={current[1] >> 7} "
              f"afc={afc} sig={current[4:12].hex()}")


if __name__ == "__main__":
    main()
