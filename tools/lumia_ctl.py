#!/usr/bin/env python3
"""
Native Linux controller for Nokia Lumia 1020 (RM-875 / eos) via libusb-1.0.

Zero-reset, low-latency NOKIA BOOTMGR / FLASH mode switcher:
  - status       : Inspect currently attached Lumia USB mode & block device
  - flash        : Catch NOKIA BOOTMGR (0421:066e) -> send NOKS -> stay in NOKIA FLASH
  - mass-storage : Catch NOKIA BOOTMGR/FLASH -> switch to 05c6:9006 Mass Storage Mode
                   and wait for /dev/sdX (with max_sectors_kb=32) + EFIESP partition
  - reboot       : Send NOKR reboot when in BOOTMGR/FLASH

IMPORTANT: Never issues USBDEVFS_RESET (which wedges NOKIA BOOTMGR Bulk-OUT).
"""

import argparse
import glob
import os
import sys
import time
from typing import Optional, Tuple

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lumia_probe import UsbSession, err_str, read_sysfs_hex, read_sysfs_dec  # noqa: E402

VID_NOKIA = 0x0421
PID_BOOTMGR = 0x066E
VID_MS = 0x045E
PID_SIMPLEIO = 0x062A
VID_QCOM = 0x05C6
PID_MSC = 0x9006
VID_LINUX = 0x1D6B
PID_GADGET = 0x0104


def find_usb_devices():
    found = []
    for d in sorted(glob.glob("/sys/bus/usb/devices/*")):
        base = os.path.basename(d)
        if ":" in base or base.startswith("usb"):
            continue
        vid = read_sysfs_hex(os.path.join(d, "idVendor"))
        pid = read_sysfs_hex(os.path.join(d, "idProduct"))
        if vid is None or pid is None:
            continue
        if vid in (VID_NOKIA, VID_MS, VID_QCOM, VID_LINUX, 0x0525):
            prod = ""
            try:
                prod = open(os.path.join(d, "product")).read().strip()
            except Exception:
                pass
            bus = read_sysfs_dec(os.path.join(d, "busnum"))
            addr = read_sysfs_dec(os.path.join(d, "devnum"))
            found.append((base, bus, addr, vid, pid, prod))
    return found


def find_qcom_block_device() -> Optional[str]:
    """Return /dev/sdX for Qualcomm 05c6:9006 Mass Storage, if attached."""
    for blk in sorted(glob.glob("/sys/block/sd*")):
        dev_name = os.path.basename(blk)
        real = os.path.realpath(blk)
        cur = real
        for _ in range(10):
            vid_p = os.path.join(cur, "idVendor")
            pid_p = os.path.join(cur, "idProduct")
            if os.path.exists(vid_p) and os.path.exists(pid_p):
                vid = read_sysfs_hex(vid_p)
                pid = read_sysfs_hex(pid_p)
                if vid == VID_QCOM and pid == PID_MSC:
                    return f"/dev/{dev_name}"
                break
            parent = os.path.dirname(cur)
            if parent == cur:
                break
            cur = parent
    return None


def nok_xfer(sess: UsbSession, ep_out: int, ep_in: int, cmd: bytes, timeout_ms: int = 2000, read_len: int = 4096) -> bytes:
    sess.write(ep_out, cmd, timeout_ms=timeout_ms)
    try:
        return sess.read(ep_in, read_len, timeout_ms=timeout_ms)
    except Exception:
        return b""


def identify_066e(sess: UsbSession, ep_out: int, ep_in: int) -> Tuple[str, bytes]:
    """Identify whether 0421:066e is BOOTMGR (0x01), FLASH (0x02), or PHONEINFO (0x03)."""
    resp = nok_xfer(sess, ep_out, ep_in, b"NOKV", timeout_ms=1000)
    if len(resp) >= 6 and resp[:4] == b"NOKV":
        mode_byte = resp[5]
        if mode_byte == 0x01:
            return "BOOTMGR", resp
        if mode_byte == 0x02:
            return "FLASH", resp
        if mode_byte == 0x03:
            return "PHONEINFO", resp
        return f"UNKNOWN_0x{mode_byte:02x}", resp
    # Fallback: try NOKI
    resp2 = nok_xfer(sess, ep_out, ep_in, b"NOKI", timeout_ms=1000)
    if resp2.startswith(b"NOK"):
        return "BOOTMGR_OR_FLASH", resp2
    return "UNRESPONSIVE", resp


def open_066e_ready(timeout_s: float = 120.0) -> Tuple[UsbSession, int, int, str, bytes]:
    deadline = time.monotonic() + timeout_s
    last_log = 0.0
    while time.monotonic() < deadline:
        try:
            sess = UsbSession(VID_NOKIA, PID_BOOTMGR)
        except FileNotFoundError:
            now = time.monotonic()
            if now - last_log > 3.0:
                print("[wait] Waiting for 0421:066e (NOKIA BOOTMGR / FLASH)...", flush=True)
                last_log = now
            time.sleep(0.05)
            continue
        except Exception as e:
            time.sleep(0.05)
            continue

        if not sess.interfaces:
            sess.close()
            time.sleep(0.05)
            continue

        if_num, _cls, ep_in, ep_out = sess.interfaces[0]
        try:
            sess.claim(if_num)
            mode, resp = identify_066e(sess, ep_out, ep_in)
            return sess, ep_out, ep_in, mode, resp
        except Exception as e:
            sess.close()
            time.sleep(0.05)
            continue

    raise TimeoutError("Timed out waiting for 0421:066e")


def cmd_status():
    devs = find_usb_devices()
    if not devs:
        print("No Lumia/Qualcomm/Linux-Gadget USB devices detected.")
    for base, bus, addr, vid, pid, prod in devs:
        tag = ""
        if (vid, pid) == (VID_NOKIA, PID_BOOTMGR):
            tag = " [NOKIA BOOTMGR / FLASH]"
        elif (vid, pid) == (VID_MS, PID_SIMPLEIO):
            tag = " [UEFI SimpleIO / Lightning+Gear]"
        elif (vid, pid) == (VID_QCOM, PID_MSC):
            tag = " [Eng SBL3 Mass Storage Mode]"
        elif vid in (VID_LINUX, 0x0525):
            tag = " [MAINLINE LINUX USB GADGET!]"
        print(f"  {base:8s} Bus {bus:03d} Dev {addr:03d}  {vid:04x}:{pid:04x}  {prod}{tag}")

    blk = find_qcom_block_device()
    if blk:
        name = os.path.basename(blk)
        max_kb = open(f"/sys/block/{name}/queue/max_sectors_kb").read().strip()
        size_sec = int(open(f"/sys/block/{name}/size").read().strip())
        parts = sorted(glob.glob(f"{blk}*"))
        print(f"  Block device: {blk} ({size_sec * 512 / (1024**3):.2f} GiB), max_sectors_kb={max_kb}, nodes={len(parts)-1} partitions")


def cmd_flash(timeout_s: float):
    sess, ep_out, ep_in, mode, resp = open_066e_ready(timeout_s)
    print(f"[ok] Caught 0421:066e (bus {sess.bus} dev {sess.addr}) in mode={mode} ({resp.hex()})")
    if mode == "BOOTMGR":
        print("[->] Sending NOKD + NOKS (switch to NOKIA FLASH)...")
        nok_xfer(sess, ep_out, ep_in, b"NOKD", timeout_ms=500)
        try:
            sess.write(ep_out, b"NOKS", timeout_ms=1000)
        except Exception:
            pass
        old_addr = sess.addr
        sess.close()
        # Wait for re-enumeration to FLASH
        t0 = time.monotonic()
        while time.monotonic() - t0 < 20.0:
            time.sleep(0.1)
            try:
                sess, ep_out, ep_in, mode, resp = open_066e_ready(timeout_s=5.0)
                if mode == "FLASH" or sess.addr != old_addr:
                    print(f"[ok] Re-enumerated (dev {sess.addr}) mode={mode}")
                    break
                sess.close()
            except Exception:
                continue

    # Stay awake and query security status
    nok_xfer(sess, ep_out, ep_in, b"NOKD", timeout_ms=500)
    ss = nok_xfer(sess, ep_out, ep_in, b"NOKXFR\x00SS", timeout_ms=1500)
    print(f"[info] NOKXFR SS ({len(ss)} B): {ss.hex()}")
    if len(ss) >= 13 and ss.startswith(b"NOKXFR"):
        print(f"  Flags raw: {ss[6:].hex()}")
    return sess, ep_out, ep_in


def cmd_mass_storage(timeout_s: float):
    blk = find_qcom_block_device()
    if blk:
        print(f"[ok] Already in Mass Storage Mode: {blk}")
        cmd_status()
        return

    sess, ep_out, ep_in = cmd_flash(timeout_s)
    print("[->] Sending NOKM (switch to Engineering SBL3 Mass Storage 05c6:9006)...")
    try:
        resp = nok_xfer(sess, ep_out, ep_in, b"NOKM", timeout_ms=1500)
        print(f"[info] NOKM resp: {resp!r}")
    except Exception as e:
        print(f"[info] NOKM write/read transitioned ({e})")

    # If NOKM returned error, try fallback NOKXFW UBF + NOKR
    if resp and b"NOK" not in resp[:3] and b"FAIL" in resp.upper():
        print("[->] Trying fallback NOKXFW UBF + NOKR...")
        nok_xfer(sess, ep_out, ep_in, b"NOKXFW\x00UBF\x00\x00\x00\x00\x01M", timeout_ms=1500)
        try:
            sess.write(ep_out, b"NOKR", timeout_ms=1000)
        except Exception:
            pass
    sess.close()

    print("[wait] Waiting for 05c6:9006 Mass Storage block device (/dev/sdX)...", flush=True)
    t0 = time.monotonic()
    while time.monotonic() - t0 < 30.0:
        blk = find_qcom_block_device()
        if blk and os.path.exists(f"{blk}21"):
            name = os.path.basename(blk)
            max_kb = open(f"/sys/block/{name}/queue/max_sectors_kb").read().strip()
            print(f"[OK] Mass Storage READY: {blk} (EFIESP = {blk}21, max_sectors_kb = {max_kb})")
            return
        time.sleep(0.25)

    print("[!] Timed out waiting for 05c6:9006 /dev/sdX21. Current status:")
    cmd_status()
    sys.exit(1)


def cmd_reboot(timeout_s: float):
    sess, ep_out, ep_in, mode, _ = open_066e_ready(timeout_s)
    print(f"[->] Connected in {mode}, sending NOKR (reboot)...")
    try:
        sess.write(ep_out, b"NOKR", timeout_ms=1000)
    except Exception:
        pass
    sess.close()
    print("[ok] Reboot command sent.")


def main():
    p = argparse.ArgumentParser(description="Native Linux controller for Lumia 1020")
    p.add_argument("action", choices=["status", "flash", "mass-storage", "reboot"])
    p.add_argument("--timeout", type=float, default=120.0)
    args = p.parse_args()

    if args.action == "status":
        cmd_status()
    elif args.action == "flash":
        sess, _, _ = cmd_flash(args.timeout)
        sess.close()
    elif args.action == "mass-storage":
        cmd_mass_storage(args.timeout)
    elif args.action == "reboot":
        cmd_reboot(args.timeout)


if __name__ == "__main__":
    main()
