#!/usr/bin/env python3
"""Build the eMMC-bootable Alpine initramfs using the verified Lumia kernel."""

import argparse
import gzip
import lzma
import os
import re
import shutil
import subprocess
import sys
import uuid
from pathlib import Path
from tempfile import TemporaryDirectory

from lumia_audio import (
    ALSA_BUILD, ALSA_MODULES, CAPTURE_MODULES, CAPTURE_REBUILT, FIRMWARE,
    MODULES, REMOTE_FW, ROOT, SPEAKER_MODULE,
)
from lumia_maximus import read_profile
from lumia_riva import FIRMWARE as RADIO_FIRMWARE
from lumia_riva import MODULES as RADIO_MODULES
from lumia_ota import sha256_file

INITRAMFS = ROOT / "linux-port/initramfs"
BASE = ALSA_BUILD / "initramfs.cpio.gz"
ALSA_TOOLS = ALSA_BUILD / "alsa-userland/record-tools.tar.gz"


def unpack_tar(archive, root):
    subprocess.run(["tar", "--no-same-owner", "-xzf", str(archive), "-C", str(root)],
                   check=True)


def install_modules(root):
    target = root / "lib/modules/lumia"
    target.mkdir(parents=True)
    audio_modules = tuple(name for name in MODULES if name not in CAPTURE_MODULES)
    audio_modules += (*ALSA_MODULES, SPEAKER_MODULE, *CAPTURE_MODULES)
    paths = (
        ALSA_BUILD / "audio-modules" /
        ("capture" if name in (*CAPTURE_REBUILT, SPEAKER_MODULE) else "") / f"{name}.ko"
        for name in audio_modules
    )
    for module in (*paths, *(ALSA_BUILD / path for path in RADIO_MODULES)):
        subprocess.run(["arm-none-eabi-strip", "--strip-unneeded", "-o",
                        str(target / module.name), str(module)], check=True)

    (target / "audio.modules").write_text("".join(f"{name}\n" for name in audio_modules))
    wireless = [Path(path).stem for path in RADIO_MODULES]
    wireless[0] += " skip_iris_reset=1"
    (target / "wireless.modules").write_text("\n".join(wireless) + "\n")


def install_firmware(root):
    adsp = root / REMOTE_FW.lstrip("/")
    maximus = adsp / "maximus"
    maximus.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(FIRMWARE, adsp / "adsp.mdt")
    for filename, data in read_profile().items():
        (maximus / filename).write_bytes(data)
    for source, destination in RADIO_FIRMWARE.items():
        target = root / destination.lstrip("/")
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(ROOT / source, target)


def install_wireless_tools(root, source):
    # Select only executables and their shared libraries from the tested ARM root.
    pending = [Path(filename) for filename in ("sbin/wpa_supplicant", "sbin/wpa_cli", "usr/sbin/iw")]
    while pending:
        filename = pending.pop()
        target = root / filename
        if target.exists():
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source / filename, target, follow_symlinks=True)
        headers = subprocess.check_output(["readelf", "-d", source / filename], text=True)
        for lib in re.findall(r"\(NEEDED\).*?\[(.*?)\]", headers):
            if any((root / folder / lib).exists() for folder in ("lib", "usr/lib")):
                continue
            found = next((Path(folder) / lib for folder in ("lib", "usr/lib")
                          if (source / folder / lib).is_file()), None)
            if found is None:
                raise FileNotFoundError(f"No dependency {lib} for {filename}")
            pending.append(found)


def pack(root, path, bootstrap=False):
    names = b".\0" + b"".join(os.fsencode(str(file.relative_to(root))) + b"\0"
                              for file in sorted(root.rglob("*")))
    # A file provides the manifest while cpio streams its output into gzip.
    with TemporaryDirectory(prefix="lumia-cpio-") as directory:
        listing = Path(directory) / "files"
        listing.write_bytes(names)
        with listing.open("rb") as source, path.open("wb") as output:
            if bootstrap:
                compressed = gzip.GzipFile(filename="", mode="wb", fileobj=output, mtime=0)
            else:
                compressed = lzma.LZMAFile(output, "wb", check=lzma.CHECK_CRC32, preset=4)
            with compressed:
                with subprocess.Popen(
                    ["cpio", "--quiet", "-o", "-0", "-H", "newc", "--owner=0:0"],
                    cwd=root, stdin=source, stdout=subprocess.PIPE,
                ) as archive:
                    shutil.copyfileobj(archive.stdout, compressed)
                    if archive.wait():
                        raise RuntimeError("cpio could not create the initramfs")


def unpack_recovery(root):
    subprocess.run(["cpio", "--quiet", "-idm", "--no-absolute-filenames", "-u"],
                   cwd=root, input=gzip.decompress(BASE.read_bytes()), check=True)


def build_bootstrap(root, checksum, output, xfs_build=None, xfs_root_uuid=None):
    root.mkdir()
    unpack_recovery(root)
    (root / "init").rename(root / "init-recovery")
    shutil.copy2(INITRAMFS / "lumia-alpine-bootstrap", root / "init")
    (root / "init").chmod(0o755)
    (root / "etc/lumia-alpine.sha256").write_text(checksum + "\n")
    if xfs_build is not None:
        modules = root / "lib/modules"
        for name in ("lib/libcrc32c.ko", "fs/xfs/xfs.ko"):
            subprocess.run(["arm-none-eabi-strip", "--strip-unneeded", "-o",
                            str(modules / Path(name).name), str(xfs_build / name)], check=True)
        (root / "etc/lumia-xfs-root.uuid").write_text(str(xfs_root_uuid) + "\n")
    pack(root, output, bootstrap=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--alpine", type=Path, required=True, help="Alpine ARMv7 minirootfs tar.gz")
    parser.add_argument("--alpine-sha256", required=True, help="published SHA-256 of the archive")
    parser.add_argument("--radio-root", type=Path, required=True, help="tested Alpine ARMv7 wireless tools")
    parser.add_argument("--output", type=Path, required=True, help="Alpine root payload")
    parser.add_argument("--bootstrap", type=Path, required=True, help="small recovery initramfs")
    parser.add_argument("--xfs-build", type=Path, help="matching kernel build with XFS modules")
    parser.add_argument("--xfs-root-uuid", type=uuid.UUID, help="filesystem UUID of the XFS root")
    args = parser.parse_args()
    if bool(args.xfs_build) != bool(args.xfs_root_uuid):
        parser.error("--xfs-build and --xfs-root-uuid must be used together")
    if sha256_file(args.alpine) != args.alpine_sha256.lower():
        raise ValueError("Alpine archive SHA-256 mismatch")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.bootstrap.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="lumia-standalone-") as directory:
        root = Path(directory) / "root"
        root.mkdir()
        unpack_tar(args.alpine, root)
        unpack_recovery(root)
        shutil.copy2(INITRAMFS / "init", root / "init")
        (root / "init").chmod(0o755)
        unpack_tar(ALSA_TOOLS, root)
        shutil.copy2(INITRAMFS / "asound.conf", root / "etc/asound.conf")
        services = root / "sbin/lumia-boot-services"
        shutil.copy2(INITRAMFS / services.name, services)
        services.chmod(0o755)
        install_modules(root)
        install_firmware(root)
        install_wireless_tools(root, args.radio_root)

        partial = Path(directory) / "initramfs.cpio.xz"
        pack(root, partial)
        checksum = sha256_file(partial)
        bootstrap = Path(directory) / "bootstrap.cpio.gz"
        build_bootstrap(Path(directory) / "bootstrap", checksum, bootstrap,
                        args.xfs_build, args.xfs_root_uuid)
        shutil.copyfile(partial, args.output)
        shutil.copyfile(bootstrap, args.bootstrap)
    for image in (args.output, args.bootstrap):
        print(f"{image} {image.stat().st_size:,} bytes")
        print(sha256_file(image))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as error:
        sys.exit(f"Standalone image build failed: {error}")
