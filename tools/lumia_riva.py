#!/usr/bin/env python3
"""Stage and load the Lumia 1020 RIVA drivers on the running USB test image."""

import argparse
import re
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from lumia_ota import push_file, sha256_file
from lumia_shell import run


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build-linux"
REMOTE = "/tmp/lumia-riva"
FIRMWARE = {
    "extracted/mainos/Windows/system32/qcwcnss8960.mbn": "/lib/firmware/wcnss.mdt",
    "linux-port/firmware/dpp/QCOM/WLAN_CLPC.PROVISION":
        "/lib/firmware/wlan/prima/WCNSS_qcom_wlan_nv.bin",
}
MODULES = (
    "drivers/remoteproc/qcom_wcnss_pil.ko",
    "drivers/net/wireless/ath/wcn36xx/wcn36xx.ko",
    "net/bluetooth/bluetooth.ko",
    "drivers/bluetooth/btqca.ko",
    "drivers/bluetooth/btqcomsmd.ko",
)
RIVA_STATE = "/sys/bus/platform/devices/3200800.riva-pil/remoteproc/remoteproc*/state"


def checked_shell(command, timeout=15):
    marker = "LUMIA_RIVA_OK"
    output = run(f"( {command} ) && echo {marker}", timeout=timeout)
    lines = output.splitlines()
    if not lines or lines[-1] != marker:
        raise RuntimeError(output.strip() or f"Phone did not confirm: {command}")
    return lines[:-1]


def stage(local, remote):
    current = checked_shell(f"if [ -f {remote} ]; then sha256sum {remote}; fi")
    if not current or current[0].split()[0] != sha256_file(local):
        push_file(str(local), remote)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, default=BUILD,
                        help="kernel build directory matching the phone")
    build = parser.parse_args().build_dir

    release = (build / "include/config/kernel.release").read_text().strip()
    version_header = (build / "include/generated/utsversion.h").read_text()
    version = re.search(r'^#define UTS_VERSION "([^"]+)"$', version_header, re.M)
    if not version:
        raise RuntimeError("Cannot read the local kernel build version")
    phone = checked_shell(
        "tr '\\000' '\\n' </proc/device-tree/compatible | grep -Fx nokia,eos"
        " && uname -r && uname -v"
    )
    if phone != ["nokia,eos", release, version[1]]:
        raise RuntimeError("The phone must run the matching Lumia 1020 kernel build")

    with TemporaryDirectory(prefix="lumia-riva-") as work:
        firmware = [(ROOT / source, target) for source, target in FIRMWARE.items()]
        modules = []
        for path in MODULES:
            module = Path(work) / Path(path).name
            subprocess.run(
                ["arm-none-eabi-strip", "--strip-unneeded", "-o", module, build / path],
                check=True,
            )
            modules.append((module, f"{REMOTE}/{module.name}"))
        for local, _ in firmware:
            if not local.is_file():
                raise FileNotFoundError(local)
        checked_shell(f"mkdir -p {REMOTE} /lib/firmware/wlan/prima")
        for local, remote in firmware + modules:
            stage(local, remote)

        for module, remote in modules:
            options = " skip_iris_reset=1" if module.stem == "qcom_wcnss_pil" else ""
            loaded = f"/sys/module/{module.stem}"
            checked_shell(f"[ -d {loaded} ] || insmod {remote}{options}")
            if options:
                checked_shell(f"grep -qx Y {loaded}/parameters/skip_iris_reset")

    checked_shell(
        "for i in $(seq 1 15); do"
        f" if grep -qx running {RIVA_STATE} 2>/dev/null"
        " && [ -d /sys/class/net/wlan0 ] && [ -d /sys/class/bluetooth/hci0 ];"
        " then exit 0; fi; sleep 1; done;"
        " echo 'Timed out waiting for RIVA, wlan0 and hci0'; exit 1",
        timeout=20,
    )
    print("RIVA is running. wlan0 and hci0 are registered.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f"RIVA bring-up failed: {error}")
