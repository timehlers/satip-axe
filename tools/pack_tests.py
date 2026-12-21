"""Package the host-side receiver tests with the matching build version."""
from io import BytesIO
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

from axe_version import source, version


def package():
    folder = f"axe-{version}-tests"
    output = Path("out") / (folder + ".zip")
    output.parent.mkdir(exist_ok=True)
    series = BytesIO()
    with ZipFile(series, "w", ZIP_DEFLATED) as app:
        app.write("debug/axe-2413-series.py", "__main__.py")
        app.write("debug/axe-direct-quad.py", "axe_quad.py")
    with ZipFile(output, "w", ZIP_DEFLATED) as archive:
        archive.write(source, f"{folder}/VERSION")
        archive.write("tools/axe_version.py", f"{folder}/axe_version.py")
        archive.write("debug/check-userspace.sh", f"{folder}/check-userspace.sh")
        for test in ("first-start", "acceptance", "stream-series", "dma-cpu",
                     "direct-quad", "power-test", "ard-dma", "2134-http"):
            archive.write(f"debug/axe-{test}.py", f"{folder}/axe-{test}.py")
        archive.writestr(f"{folder}/axe-2413-series.pyz", series.getvalue())
    print(output)


if __name__ == "__main__":
    package()
