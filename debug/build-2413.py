"""Bundle the same TS reader used by the RC13 probes for a LAN host."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

here = Path(__file__).resolve().parent
target = here.parent / "out" / "axe-2413-series.pyz"
target.parent.mkdir(exist_ok=True)
with ZipFile(target, "w", ZIP_DEFLATED) as archive:
    archive.write(here / "axe-2413-series.py", "__main__.py")
    archive.write(here / "axe-direct-quad.py", "axe_quad.py")
print(target)
