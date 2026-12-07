#!/usr/bin/env python3
"""
One-command PureView camera capture CLI for Nokia Lumia 1020 (RM-875 / eos)
running Mainline Linux 6.12 LTS.

Features:
  - Modes: 41mp (7728x5368 native), 10mp (3864x2684 2x2 binned), 320 (320x240 center crop)
  - Contrast-detection Auto-Focus (--af) or manual VCM lens position (--focus 0..1023)
  - Ball-bearing OIS (--ois off|center|still|video via ON Semi LC898111A @ 0x3E)
  - Mansell AF-Assist / Video LED (--af-led) and Xenon HV flash self-test (--xenon-test)
  - Automatic mechanical leaf shutter open (0xb4) & safe park/close (0xb1)
  - High-speed USB TCP RAW10 pull (~14.5 MB/s) -> PNG + 16-bit Bayer GRBG Adobe DNG 1.4
"""

import argparse
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO_ROOT, "tools"))
import lumia_ota as ota

PHONE_IP = "172.16.42.1"
RAW_PORT = 2325

OIS_MODES = {"off": 0, "center": 1, "still": 2, "video": 3}

MOD_LOCAL = {
    "/lib/modules/lumia/lumia-csi-probe.ko": os.path.join(REPO_ROOT, "build-linux/lumia-camera/lumia-csi-probe.ko"),
    "/lib/modules/lumia/lumia-galileo2-probe.ko": os.path.join(REPO_ROOT, "build-linux/lumia-camera/lumia-galileo2-probe.ko"),
    "/lib/modules/lumia/leds-nokia-eos-mansell.ko": os.path.join(REPO_ROOT, "build-linux/lumia-camera/leds-nokia-eos-mansell.ko"),
    "/lib/firmware/nokia-eos-lc898111a-ois.bin": os.path.join(REPO_ROOT, "linux-port/firmware/nokia-eos-lc898111a-ois.bin"),
}


def ensure_phone_assets(force_push: bool = False) -> None:
    check_cmd = " && ".join(f"[ -f '{rp}' ]" for rp in MOD_LOCAL) + " && echo ALL_OK || echo MISSING"
    res = ota.run_shell(check_cmd)
    if force_push or "ALL_OK" not in res:
        print("[setup] Syncing camera modules & OIS firmware to phone...")
        ota.run_shell("mkdir -p /lib/modules/lumia /lib/firmware")
        for rp, lp in MOD_LOCAL.items():
            if not os.path.isfile(lp):
                raise FileNotFoundError(f"Missing local artifact: {lp}")
            ota.push_file(lp, rp)


def ensure_mansell() -> None:
    ota.run_shell("""
lsmod | grep -q leds_nokia_eos_mansell || insmod /lib/modules/lumia/leds-nokia-eos-mansell.ko 2>/dev/null || true
if [ ! -e /sys/bus/i2c/devices/2-0028 ]; then
  echo nokia-eos-mansell 0x28 > /sys/bus/i2c/devices/i2c-2/new_device 2>/dev/null || true
fi
""")


def set_af_led(on: bool) -> None:
    ensure_mansell()
    ota.run_shell(f"echo {1 if on else 0} > /sys/class/leds/nokia-eos:flash/brightness 2>/dev/null || true")


def close_shutter() -> None:
    ota.run_shell("""
rmmod lumia_galileo2_probe 2>/dev/null || true
rmmod lumia_csi_probe 2>/dev/null || true
insmod /lib/modules/lumia/lumia-galileo2-probe.ko scene_actuator_init=1 shutter_cmd=0xb1
rmmod lumia_galileo2_probe 2>/dev/null || true
""")
    print("[shutter] Mechanical leaf shutter parked CLOSED (0xb1).")


def capture_raw10(mode: str, exposure: int, gain: int, focus: int, ois: int, out_raw: str) -> tuple[int, int, int]:
    if mode == "41mp":
        w, h, stride = 7728, 5368, 9664
        mode_args = "stream_full=1 full_line_pck=16384"
    elif mode == "10mp":
        w, h, stride = 3864, 2684, 4832
        mode_args = "stream_crop=0"
    elif mode == "320":
        w, h, stride = 320, 240, 400
        mode_args = "stream_crop=1"
    else:
        raise ValueError(f"Unknown mode: {mode}")

    focus_arg = f"focus_pos={focus}" if focus >= 0 else ""
    ois_arg = f"ois_mode={ois}" if ois > 0 else ""

    cmd = f"""
rmmod lumia_galileo2_probe 2>/dev/null || true
rmmod lumia_csi_probe 2>/dev/null || true
insmod /lib/modules/lumia/lumia-csi-probe.ko ispif_test=1 capture_test=1 wm_zero_size=0
insmod /lib/modules/lumia/lumia-galileo2-probe.ko stream_bpp=10 {mode_args} stream_pattern=0 scene_exposure={exposure} scene_gain={gain} scene_vendor_init=1 scene_bridge_init=1 scene_mode_patch=1 scene_vt_div=1 scene_actuator_init=1 shutter_cmd=0xb4 {focus_arg} {ois_arg}
RC=$?
echo "CAPTURE_RC=$RC"
dmesg | grep -E "OIS active|VCM focus|RAW10 DMA|packets 0 ->|error -" | tail -n 6
rmmod lumia_galileo2_probe 2>/dev/null || true
"""
    out = ota.run_shell(cmd, timeout=30.0)
    if "CAPTURE_RC=0" not in out:
        ota.run_shell("rmmod lumia_csi_probe 2>/dev/null || true")
        raise RuntimeError(f"Camera capture failed:\n{out}")

    ota.run_shell(f"(nc -l -s {PHONE_IP} -p {RAW_PORT} < /sys/kernel/debug/lumia-vfe33/raw10) >/dev/null 2>&1 &")
    time.sleep(0.25)
    t0 = time.monotonic()
    s = socket.create_connection((PHONE_IP, RAW_PORT), timeout=30)
    chunks = []
    while True:
        b = s.recv(1048576)
        if not b:
            break
        chunks.append(b)
    s.close()
    data = b"".join(chunks)
    dt = time.monotonic() - t0
    ota.run_shell("rmmod lumia_csi_probe 2>/dev/null || true")

    expected = stride * h
    if len(data) != expected:
        raise RuntimeError(f"Short RAW10 transfer: got {len(data)} bytes, expected {expected}")

    with open(out_raw, "wb") as f:
        f.write(data)
    print(f"[capture] {mode} ({w}x{h}) pulled {len(data):,} B in {dt:.2f}s ({len(data)/1e6/max(dt,1e-3):.1f} MB/s)")
    return w, h, stride


def score_raw10_320(path: str) -> float:
    data = open(path, "rb").read()
    # Center 200x160 contrast gradient energy on 320x240 RAW10 (stride 400)
    st = 400
    acc = 0.0
    cnt = 0
    for y in range(40, 200, 2):
        r0 = y * st
        r2 = (y + 2) * st
        for g in range(15, 65):  # x = 60..260 (4 px per 5 bytes)
            p = data[r0 + g * 5]
            dx = data[r0 + g * 5 + 2] - p
            dy = data[r2 + g * 5] - p
            acc += dx * dx + dy * dy
            cnt += 1
    return acc / max(cnt, 1)


def run_autofocus(exposure: int, gain: int) -> int:
    print("[af] Running 6-point center contrast autofocus sweep (320x240)...")
    best_pos, best_score = 350, -1.0
    with tempfile.TemporaryDirectory() as td:
        for pos in (150, 275, 400, 525, 650, 775):
            rawp = os.path.join(td, f"af_{pos}.raw10")
            capture_raw10("320", min(exposure, 2000), gain, pos, 0, rawp)
            sc = score_raw10_320(rawp)
            print(f"  pos={pos:4d} -> sharpness={sc:.2f}")
            if sc > best_score:
                best_score, best_pos = sc, pos
        # Fine 2-point bracket around peak
        for delta in (-55, 55):
            pos = max(0, min(1023, best_pos + delta))
            rawp = os.path.join(td, f"af_fine_{pos}.raw10")
            capture_raw10("320", min(exposure, 2000), gain, pos, 0, rawp)
            sc = score_raw10_320(rawp)
            print(f"  pos={pos:4d} -> sharpness={sc:.2f} (fine)")
            if sc > best_score:
                best_score, best_pos = sc, pos
    print(f"[af] Locked VCM focus_pos={best_pos} (sharpness={best_score:.2f})")
    return best_pos


def main() -> None:
    ap = argparse.ArgumentParser(description="Nokia Lumia 1020 PureView Mainline Linux Capture CLI")
    ap.add_argument("--mode", choices=["41mp", "10mp", "320"], default="41mp", help="Capture resolution mode")
    ap.add_argument("--out", default=os.path.join(REPO_ROOT, "build-linux/lumia-camera/capture"),
                    help="Output file prefix (writes .raw10, .png, .dng)")
    ap.add_argument("--exposure", type=int, default=2200, help="Coarse exposure in lines (default 2200)")
    ap.add_argument("--gain", type=int, default=256, help="Analog gain code 52..520 (default 256)")
    ap.add_argument("--focus", type=int, default=-1, help="Manual VCM focus DAC 0..1023 (-1=unchanged)")
    ap.add_argument("--af", action="store_true", help="Run contrast-detection autofocus sweep first")
    ap.add_argument("--ois", choices=list(OIS_MODES.keys()), default="still", help="LC898111A OIS mode")
    ap.add_argument("--af-led", action="store_true", help="Enable Mansell AF-Assist LED during capture")
    ap.add_argument("--xenon-test", action="store_true", help="Run one safe Mansell Xenon charge+strobe test and exit")
    ap.add_argument("--close-only", action="store_true", help="Only park/close the mechanical shutter (0xb1) and exit")
    ap.add_argument("--keep-open", action="store_true", help="Keep mechanical shutter open after capture")
    ap.add_argument("--flip180", action="store_true", help="Rotate output PNG 180 degrees")
    ap.add_argument("--push", action="store_true", help="Force re-push kernel modules & firmware to phone")
    args = ap.parse_args()

    ensure_phone_assets(force_push=args.push)

    if args.close_only:
        close_shutter()
        return

    if args.xenon_test:
        ensure_mansell()
        print("[xenon] Charging HV capacitor & firing one Xenon strobe test...")
        out = ota.run_shell("echo 1 > /sys/bus/i2c/devices/2-0028/xenon_strobe && dmesg | grep -i mansell | tail -n 4")
        print(out.strip())
        return

    try:
        if args.af_led:
            set_af_led(True)
        focus = run_autofocus(args.exposure, args.gain) if args.af else args.focus

        raw_path = args.out + ".raw10"
        png_path = args.out + ".png"
        dng_path = args.out + ".dng"
        os.makedirs(os.path.dirname(os.path.abspath(raw_path)), exist_ok=True)

        w, h, _ = capture_raw10(args.mode, args.exposure, args.gain, focus, OIS_MODES[args.ois], raw_path)
    finally:
        if args.af_led:
            set_af_led(False)
        if not args.keep_open:
            close_shutter()

    conv_cmd = [
        sys.executable,
        os.path.join(REPO_ROOT, "tools/lumia_raw10_convert.py"),
        raw_path,
        "--width", str(w),
        "--height", str(h),
        "--png", png_path,
        "--dng", dng_path,
    ]
    if args.flip180:
        conv_cmd.append("--flip180")
    subprocess.check_call(conv_cmd)
    print(f"[done] Saved:\n  RAW10: {raw_path}\n  PNG  : {png_path}\n  DNG  : {dng_path}")


if __name__ == "__main__":
    main()
