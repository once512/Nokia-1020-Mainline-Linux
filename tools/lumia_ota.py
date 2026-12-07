#!/usr/bin/env python3
"""
Zero-touch USB OTA deployer for Nokia Lumia 1020 (RM-875) running Mainline Linux.

Transfers kernel/DTB/initramfs directly over USB CDC-ECM Ethernet (172.16.42.1)
onto the phone's unlocked split-EFIESP (/dev/mmcblk0p21), verifies split-BPB
safety (reserved_sectors == 0xFFFF) and read-back SHA-256 from eMMC, and
optionally triggers a clean hardware reboot!
"""

import argparse
import hashlib
import os
import socket
import struct
import sys
import time

HOST = "172.16.42.1"
SHELL_PORT = 2323
DATA_PORT = 2324


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(65536)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def run_shell(cmd: str, timeout: float = 30.0) -> str:
    last_err = None
    for _ in range(40):
        try:
            s = socket.create_connection((HOST, SHELL_PORT), timeout=3.0)
            s.settimeout(timeout)
            s.sendall((cmd + "\nexit\n").encode("utf-8"))
            chunks = []
            while True:
                data = s.recv(4096)
                if not data:
                    break
                chunks.append(data)
            s.close()
            return b"".join(chunks).decode("utf-8", errors="replace")
        except OSError as e:
            last_err = e
            time.sleep(0.35)
    raise RuntimeError(f"Phone shell unreachable at {HOST}:{SHELL_PORT}: {last_err}")


def push_file(local_path: str, remote_path: str) -> str:
    expected_sha = sha256_file(local_path)
    size = os.path.getsize(local_path)
    tmp_path = remote_path + ".tmp"

    # Spawn a detached one-shot nc receiver on DATA_PORT with </dev/null so it exits
    # cleanly on client EOF, and writes a marker file when finished.
    run_shell(
        f"rm -f '{tmp_path}' /tmp/.ota_done && "
        f"(nc -l -s {HOST} -p {DATA_PORT} </dev/null > '{tmp_path}' && "
        "touch /tmp/.ota_done) >/dev/null 2>&1 &"
    )

    data_sock = None
    for _ in range(30):
        try:
            data_sock = socket.create_connection((HOST, DATA_PORT), timeout=2.0)
            break
        except OSError:
            time.sleep(0.1)
    if data_sock is None:
        raise RuntimeError(f"Failed to connect to phone data port {DATA_PORT}")

    t0 = time.monotonic()
    with open(local_path, "rb") as f:
        while True:
            buf = f.read(65536)
            if not buf:
                break
            data_sock.sendall(buf)
    data_sock.shutdown(socket.SHUT_WR)
    data_sock.close()

    # Wait for receiver to flush & touch /tmp/.ota_done
    out = ""
    for _ in range(60):
        out = run_shell(
            f"if [ -f /tmp/.ota_done ]; then sha256sum '{tmp_path}'; else echo WAIT; fi"
        ).strip()
        if "WAIT" not in out:
            break
        time.sleep(0.25)
    dt = time.monotonic() - t0

    if expected_sha not in out:
        raise RuntimeError(
            f"SHA-256 mismatch on {remote_path}!\n"
            f"  Expected: {expected_sha}\n"
            f"  Phone:    {out}"
        )

    mv_out = run_shell(f"mv -f '{tmp_path}' '{remote_path}' && rm -f /tmp/.ota_done && sync && echo OK")
    if "OK" not in mv_out:
        raise RuntimeError(f"Atomic move failed for {remote_path}: {mv_out}")

    rate = (size / 1024.0 / 1024.0) / max(dt, 0.001)
    print(f"  [OK] {os.path.basename(local_path)} ({size:,} B, {rate:.1f} MB/s) -> {remote_path}")
    print(f"       SHA256={expected_sha[:16]}...")
    return expected_sha


def main():
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(line_buffering=True)
    ap = argparse.ArgumentParser(description="Zero-touch USB OTA deployer for Lumia 1020")
    ap.add_argument("--zimage", help="Path to zImage")
    ap.add_argument("--dtb", help="Path to qcom-msm8960-nokia-eos.dtb")
    ap.add_argument("--initramfs", help="Path to initramfs.cpio.gz")
    ap.add_argument("--alpine-root", help="Path to the local Alpine root payload (alpine-root.cpio.xz)")
    ap.add_argument("--efi", help="Path to lumia_boot.efi (installed as /efi/boot/bootarm.efi)")
    ap.add_argument("--reboot", action="store_true", help="Reboot phone after verified write")
    args = ap.parse_args()

    files = []
    if args.zimage:
        files.append((args.zimage, "/mnt/efiesp/linux/zImage"))
    if args.dtb:
        files.append((args.dtb, "/mnt/efiesp/linux/nokia-eos.dtb"))
    if args.initramfs:
        files.append((args.initramfs, "/mnt/efiesp/linux/initramfs.cpio.gz"))
    if args.alpine_root:
        files.append((args.alpine_root, "/mnt/efiesp/linux/alpine-root.cpio.xz"))
    if args.efi:
        files.append((args.efi, "/mnt/efiesp/efi/boot/bootarm.efi"))

    if not files:
        ap.error("Specify at least one of --zimage, --dtb, --initramfs, --alpine-root, --efi")

    for lp, _ in files:
        if not os.path.isfile(lp):
            sys.exit(f"ERROR: file not found: {lp}")

    print("[1/4] Verifying split-EFIESP (/dev/mmcblk0p21) BPB reserved_sectors == 0xFFFF...")
    bpb_hex = run_shell("dd if=/dev/mmcblk0p21 bs=1 skip=14 count=2 2>/dev/null | od -tx1 -An")
    tokens = bpb_hex.split()
    if tokens[:2] != ["ff", "ff"]:
        sys.exit(f"SAFETY ABORT: /dev/mmcblk0p21 BPB reserved_sectors != ff ff (got: {bpb_hex.strip()})")
    print("  [OK] Split-EFIESP BPB verified: reserved_sectors = 0xFFFF (WP8.1 half untouched)")

    print("[2/4] Mounting /dev/mmcblk0p21 rw at /mnt/efiesp...")
    mout = run_shell(
        "mkdir -p /mnt/efiesp && "
        "(mountpoint -q /mnt/efiesp && umount /mnt/efiesp || true) && "
        "mount -t vfat -o rw /dev/mmcblk0p21 /mnt/efiesp && "
        "mkdir -p /mnt/efiesp/linux && "
        "df -h /mnt/efiesp && echo MOUNT_OK"
    )
    if "MOUNT_OK" not in mout:
        sys.exit(f"ERROR: failed to mount /dev/mmcblk0p21:\n{mout}")
    for line in mout.splitlines():
        if "mmcblk0p21" in line:
            print(" ", line)

    print("[3/4] Streaming & verifying payloads over USB Ethernet...")
    expected = {}
    try:
        for lp, rp in files:
            expected[rp] = push_file(lp, rp)
    finally:
        run_shell("sync && umount /mnt/efiesp || true")

    print("[4/4] Clean read-back SHA-256 verification from eMMC...")
    check_cmds = " && ".join(f"sha256sum '{rp}'" for _, rp in files)
    verify = run_shell(
        "mount -t vfat -o ro /dev/mmcblk0p21 /mnt/efiesp && "
        f"{check_cmds} && "
        "umount /mnt/efiesp && echo VERIFY_OK"
    )
    if "VERIFY_OK" not in verify:
        sys.exit(f"ERROR: read-back verification failed:\n{verify}")
    for rp, sha in expected.items():
        if sha not in verify:
            sys.exit(f"ERROR: read-back SHA mismatch for {rp}!\n{verify}")
    print("  [OK] All files verified bit-for-bit on eMMC and cleanly unmounted!")

    if args.reboot:
        print("[REBOOT] Triggering clean reboot...")
        try:
            run_shell("(sleep 0.2; sync; mount -o remount,ro / 2>/dev/null || true; sync; reboot -f) >/dev/null 2>&1 & echo REBOOTING", timeout=5.0)
        except Exception:
            pass
        print("  Reboot command sent!")


if __name__ == "__main__":
    main()
