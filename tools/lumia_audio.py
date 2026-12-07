#!/usr/bin/env python3
"""Stage the Lumia 1020 audio modules and start the ADSP over USB."""

import argparse
import re
import sys
import tempfile
from pathlib import Path

from lumia_maximus import read_profile
from lumia_ota import push_file, sha256_file
from lumia_shell import run


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build-linux/lumia-audio"
ALSA_BUILD = ROOT / "build-linux/lumia-alsa"
FIRMWARE = ROOT / "extracted/mainos/Windows/system32/qcadsp8960.mbn"
REMOTE_MODULES = "/tmp/lumia-audio"
REMOTE_FW = "/lib/firmware/qcom/msm8960/nokia/eos"
SLIMBUS = "/sys/bus/platform/devices/28080000.slim"
ADSP = "/sys/bus/platform/devices/28400000.remoteproc"
MODULES = ("slimbus", "slim-qcom-ctrl", "wcd9310-slim-id", "qcom_msm8960_adsp")
ALSA_MODULES = (
    "pdr_interface", "apr", "q6core", "q6afe", "snd", "snd-timer", "snd-pcm",
    "snd-q6dsp-common", "snd-compress", "snd-soc-core", "q6afe-dai", "q6asm",
    "q6adm", "q6routing", "q6asm-dai",
)
CAPTURE_MODULES = ("wcd9310-slim-id", "snd-soc-qcom-common", "lumia-eos-audio")
SPEAKER_MODULE = "lumia-maximus"
CAPTURE_REBUILT = (
    *CAPTURE_MODULES, "slimbus", "slim-qcom-ctrl", "apr", "q6afe", "q6afe-dai", "q6asm",
    "q6adm",
)


def checked_shell(command, timeout=12):
    marker = "LUMIA_AUDIO_OK"
    output = run(f"( {command} ) 2>&1 && echo {marker}", timeout=timeout)
    lines = output.splitlines()
    if not lines or lines[-1] != marker:
        raise RuntimeError(output.strip() or f"Phone did not confirm: {command}")
    return lines[:-1]


def stage(local, remote):
    checksum = checked_shell(f"if [ -f {remote} ]; then sha256sum {remote}; fi")
    if not checksum or checksum[0].split()[0] != sha256_file(local):
        push_file(str(local), remote)


def stage_speaker_profile():
    try:
        profile = read_profile()
    except (OSError, ValueError) as error:
        print(f"Speaker firmware unavailable: {error}", file=sys.stderr)
        return

    remote_dir = f"{REMOTE_FW}/maximus"
    checked_shell(f"mkdir -p {remote_dir}")
    with tempfile.TemporaryDirectory(prefix="lumia-maximus-") as directory:
        for filename, data in profile.items():
            local = Path(directory) / filename
            local.write_bytes(data)
            stage(local, f"{remote_dir}/{filename}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--alsa", action="store_true",
                        help="also load APR and the QDSP6 ALSA services")
    parser.add_argument("--capture", action="store_true",
                        help="register the Lumia internal microphone ALSA card")
    args = parser.parse_args()
    if args.capture:
        args.alsa = True
    build = ALSA_BUILD if args.alsa else BUILD
    release = (build / "include/config/kernel.release").read_text().strip()
    module_dir = BUILD
    modules = MODULES
    if args.alsa:
        uts = (build / "include/generated/utsversion.h").read_text()
        version = re.search(r'^#define UTS_VERSION "([^"]+)"$', uts, re.M)
        if not version or checked_shell("uname -v") != [version[1]]:
            raise RuntimeError("Boot the ALSA test kernel before loading the ALSA services")
        module_dir = build / "audio-modules"
        modules += ALSA_MODULES

    speaker = False
    if args.capture:
        checked_shell("test -f /proc/device-tree/sound/compatible")
        speaker = bool(checked_shell(
            "if test -d /proc/device-tree/sound/mi2s-playback-dai-link/codec; then echo speaker; fi"
        ))
        modules = tuple(name for name in modules if name not in CAPTURE_MODULES)
        if speaker:
            modules += (SPEAKER_MODULE,)
        modules += CAPTURE_MODULES
    files = []
    for name in modules:
        directory = module_dir
        if args.capture and name in (*CAPTURE_REBUILT, SPEAKER_MODULE):
            directory /= "capture"
        files.append((directory / f"{name}.ko", f"{REMOTE_MODULES}/{name}.ko"))
    files.append((FIRMWARE, f"{REMOTE_FW}/adsp.mdt"))
    for local, _ in files:
        if not local.is_file():
            raise FileNotFoundError(local)

    phone = checked_shell(
        "tr '\\000' '\\n' </proc/device-tree/compatible | grep -Fx nokia,eos"
        f" && test -d {SLIMBUS} && test -d {ADSP} && uname -r"
    )
    if phone != ["nokia,eos", release]:
        raise RuntimeError("Boot the Lumia with the audio device tree and matching kernel")

    checked_shell(f"mkdir -p {REMOTE_MODULES} {REMOTE_FW}")
    for local, remote in files:
        stage(local, remote)
    if speaker:
        stage_speaker_profile()
    for name in modules:
        loaded = f"/sys/module/{name.replace('-', '_')}"
        checked_shell(f"[ -d {loaded} ] || insmod {REMOTE_MODULES}/{name}.ko")

    checked_shell(
        f"set -- {ADSP}/remoteproc/remoteproc*/state; [ -f \"$1\" ] || exit 1;"
        ' [ "$(cat "$1")" = running ] || echo start >"$1"'
    )
    for line in checked_shell(
        " for i in $(seq 1 6); do"
        " ls /sys/bus/rpmsg/devices | grep 'apr_audio_svc' && exit 0;"
        " sleep 1; done; echo 'ADSP audio APR channel did not appear'; exit 1"
    ):
        print(line)
    codec_id = checked_shell(
        "if [ -L /sys/bus/slimbus/devices/217:60:1:0/driver ]; then"
        " dmesg | grep 'WCD9310 ID' | tail -1; fi"
    )
    print(codec_id[0] if codec_id else "WCD9310 identification has not completed on this boot")
    if args.alsa:
        for line in checked_shell(
            "for service in 3 4 7 8; do"
            ' path="/sys/bus/aprbus/devices/aprsvc:service:4:$service";'
            ' [ -L "$path/driver" ] && readlink "$path/driver" || exit 1; done'
        ):
            print(Path(line).name)
        for line in checked_shell(
            "for driver in q6afe-dai q6asm-dai q6routing; do"
            ' ls -d "/sys/bus/platform/drivers/$driver"/*remoteproc* >/dev/null || exit 1;'
            ' echo "$driver"; done'
        ):
            print(line)
    if args.capture:
        for line in checked_shell(
            "test -L /sys/bus/platform/devices/sound/driver && cat /proc/asound/pcm"
            " && grep -qi capture /proc/asound/pcm"
        ):
            print(line)


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(f"Audio bring-up failed: {error}")
