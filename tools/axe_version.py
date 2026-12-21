"""Single source of firmware version for the build and host tests."""
from pathlib import Path
import re

here = Path(__file__).resolve().parent
source = here / "VERSION"
if not source.exists():
    source = here.parent / "VERSION"
version = source.read_text(encoding="ascii").strip()
if not re.fullmatch(r"[1-9][0-9]*(?:-rc[1-9][0-9]*)?", version):
    raise ValueError("VERSION must be a positive build number, optionally followed by -rcN")
stage = version.split("-")[0]
if __name__ == "__main__":
    print(version)
