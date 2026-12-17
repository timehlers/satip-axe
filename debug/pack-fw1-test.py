"""Build a separate test stick for the IDL4K FW2-default receiver."""
import hashlib
from pathlib import Path
import sys
import zipfile

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tools"))
from pack_usb_boot import autoscr

# updatefw runs at 84000000. On return the receiver's bootcmd runs
# nboot.jffs2 $load_addr fw2-nand0 and expects autostart=yes.
commands = b"""echo AXE FW1 test
setenv autostart no
setenv verify yes
if nboot.jffs2 85000000 fw1-nand0; then
    if iminfo 85000000; then
        setenv bootargs axe.bootwdt=1
        bootm 85000000
    fi
fi
setenv autostart yes
echo AXE FW1 test returned
"""

if __name__ == "__main__":
    script = autoscr(commands, b"AXE IDL4K FW1 test")
    output = root / "out/satip-axe-100-rc3-fw1-test.zip"
    output.parent.mkdir(exist_ok=True)
    with zipfile.ZipFile(output, "x") as archive:
        archive.writestr("idl4k.scr", script)
        archive.writestr("SHA256SUMS", hashlib.sha256(script).hexdigest() + "  idl4k.scr\n")
    print(output)
