"""Receive AXE extended netconsole on a trusted LAN; source filtering is not authentication."""
import argparse
from datetime import datetime, timezone
from ipaddress import IPv4Address
import socket
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receiver", type=IPv4Address, help="local IPv4 address")
    parser.add_argument("box", type=IPv4Address, help="AXE IPv4 address")
    args = parser.parse_args()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind((str(args.receiver), 6666))
        with tempfile.NamedTemporaryFile(dir=".", prefix="axe-netconsole-",
                                         suffix=".log", delete=False) as log:
            print(f"UDP {args.receiver}:6666 from {args.box} -> {log.name}", flush=True)
            while True:
                data, (host, port) = sock.recvfrom(65535)
                if host != str(args.box) or port != 6665:
                    continue
                stamp = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
                line = stamp.encode() + b" " + data.rstrip(b"\n") + b"\n"
                log.write(line)
                log.flush()
                print(line.decode("ascii", "backslashreplace").rstrip().replace("\x1b", "\\x1b"),
                      flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
