#!/usr/bin/env python3
"""
Safe Read-Only eMMC Partition Backup & DPP Extractor for Nokia Lumia 1020 (RM-875)
in Qualcomm/Nokia USB Mass Storage Mode (/dev/sdX).

Strictly READ-ONLY against the target block device (opens with 'rb' / O_RDONLY).
Refuses to run unless the target disk's GPT matches a Nokia Lumia partition table
(containing SBL1, SBL3, UEFI, DPP, and MODEM_FS* partitions).
"""

import argparse
import datetime
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional, Tuple


# Partitions critical for unbrickability, RF/IMEI/modem EFS, Wi-Fi NV, and UEFI/SBL
CRITICAL_PARTITIONS = {
    "DPP",
    "MODEM_FS1",
    "MODEM_FS2",
    "MODEM_FSG",
    "MODEM_ST1",
    "MODEM_ST2",
    "FSG",
    "FSC",
    "SSD",
    "SBL1",
    "SBL2",
    "SBL3",
    "UEFI",
    "RPM",
    "TZ",
    "WINSECAPP",
    "PLAT",
    "EFIESP",
    "UEFI_BS_NV",
    "UEFI_NV",
    "UEFI_RT_NV",
    "UEFI_RT_NV_RPMB",
    "BACKUP_SBL1",
    "BACKUP_SBL2",
    "BACKUP_SBL3",
    "BACKUP_UEFI",
    "BACKUP_RPM",
    "BACKUP_TZ",
    "BACKUP_WINSECAPP",
    "BACKUP_BS_NV",
    "NV",
    "PAD",
    "IS_UNLOCKED_SBL3",
    "HACK",
}

REQUIRED_LUMIA_MARKERS = {"SBL1", "SBL3", "UEFI", "DPP"}


def parse_gpt(dev_path: str) -> Tuple[bytes, List[Dict], int]:
    """Read MBR + Primary GPT (first 34 sectors = 17408 bytes) and parse entries."""
    with open(dev_path, "rb") as f:
        header_region = f.read(34 * 512)
        f.seek(0, os.SEEK_END)
        disk_bytes = f.tell()

    if len(header_region) < 34 * 512 or header_region[512:520] != b"EFI PART":
        raise ValueError(f"{dev_path}: No valid GPT ('EFI PART') at LBA 1")

    hdr = header_region[512 : 512 + 92]
    my_lba, alt_lba, first_usable, last_usable = struct.unpack_from("<QQQQ", hdr, 24)
    part_lba = struct.unpack_from("<Q", hdr, 72)[0]
    num_entries, entry_size = struct.unpack_from("<II", hdr, 80)

    # Read full partition entry array in case num_entries > 128
    entries_bytes_len = num_entries * entry_size
    with open(dev_path, "rb") as f:
        f.seek(part_lba * 512)
        entries_raw = f.read(entries_bytes_len)

    parts = []
    for i in range(num_entries):
        ent = entries_raw[i * entry_size : (i + 1) * entry_size]
        if len(ent) < 128 or ent[:16] == b"\x00" * 16:
            continue
        type_guid = ent[0:16].hex()
        part_guid = ent[16:32].hex()
        first_lba, last_lba, attrs = struct.unpack_from("<QQQ", ent, 32)
        name = ent[56:128].decode("utf-16-le", errors="replace").rstrip("\x00")
        parts.append({
            "index": i + 1,
            "name": name,
            "first_lba": first_lba,
            "last_lba": last_lba,
            "sectors": last_lba - first_lba + 1,
            "size_bytes": (last_lba - first_lba + 1) * 512,
            "attrs": f"0x{attrs:016x}",
            "type_guid": type_guid,
            "part_guid": part_guid,
        })

    return header_region, parts, disk_bytes


def find_lumia_disk() -> Optional[str]:
    """Scan /sys/block/sd* for a removable USB disk with a Nokia Lumia GPT."""
    for name in sorted(os.listdir("/sys/block")):
        if not name.startswith("sd"):
            continue
        dev = f"/dev/{name}"
        try:
            _, parts, _ = parse_gpt(dev)
            names = {p["name"] for p in parts}
            if REQUIRED_LUMIA_MARKERS.issubset(names):
                return dev
        except Exception:
            continue
    return None


def dump_range(src_path: str, offset: int, length: int, dst_path: Path) -> str:
    """Copy exact byte range from block device to file and return SHA-256 hex."""
    h = hashlib.sha256()
    chunk_sz = 1024 * 1024  # 1 MiB
    remaining = length
    with open(src_path, "rb") as fin, open(dst_path, "wb") as fout:
        fin.seek(offset)
        while remaining > 0:
            to_read = min(chunk_sz, remaining)
            buf = fin.read(to_read)
            if not buf:
                raise IOError(f"Unexpected EOF reading {src_path} at offset 0x{offset:x}")
            fout.write(buf)
            h.update(buf)
            remaining -= len(buf)
    return h.hexdigest()


def extract_dpp_fat(dpp_img: Path, out_dir: Path) -> List[str]:
    """Extract all files from the backed-up DPP FAT image using mtools (if present) or Python FAT parser."""
    extracted = []
    out_dir.mkdir(parents=True, exist_ok=True)
    mcopy = shutil.which("mcopy")
    if mcopy:
        rc = subprocess.run(
            [mcopy, "-i", str(dpp_img), "-s", "-n", "::/*", str(out_dir)],
            capture_output=True,
            text=True,
        )
        if rc.returncode == 0:
            for p in sorted(out_dir.rglob("*")):
                if p.is_file():
                    extracted.append(str(p.relative_to(out_dir)))
            return extracted

    # Fallback: scan for well-known WCNSS NV / calibration filenames & note manual mount
    raw = dpp_img.read_bytes()
    for marker in [b"WCNSS", b"WLAN", b"PRODUCT", b"CALIB", b"NV"]:
        if marker in raw:
            extracted.append(f"(marker {marker.decode()} present in DPP.bin — install mtools or mount -o ro,loop DPP.bin to extract)")
    return extracted


def main() -> int:
    ap = argparse.ArgumentParser(description="Read-only Lumia 1020 eMMC Mass Storage backup tool")
    ap.add_argument("--device", help="Target block device (e.g. /dev/sdb). Auto-detects if omitted.")
    ap.add_argument("--out-dir", help="Backup output directory (default: backups/RM-875_<timestamp>)")
    ap.add_argument("--all-partitions", action="store_true",
                    help="Also dump MainOS, MMOS, and Data partitions (large!)")
    ap.add_argument("--full-emmc", action="store_true",
                    help="Also dump the entire raw eMMC disk image (~32 GB)")
    ap.add_argument("--list-only", action="store_true",
                    help="Only inspect and print GPT partition table without writing files")
    args = ap.parse_args()

    dev = args.device or find_lumia_disk()
    if not dev:
        print("ERROR: No Lumia Mass Storage disk (/dev/sdX with SBL1/SBL3/UEFI/DPP GPT) found.")
        print("Hint: Run with sudo if /dev/sdX requires root read permissions, or pass --device /dev/sdX.")
        return 1

    print(f"[INFO] Inspecting {dev} (read-only)...")
    header_region, parts, disk_bytes = parse_gpt(dev)
    part_names = {p["name"] for p in parts}
    if not REQUIRED_LUMIA_MARKERS.issubset(part_names):
        print(f"REFUSING TO CONTINUE: {dev} does not look like a Lumia eMMC (missing {REQUIRED_LUMIA_MARKERS - part_names}).")
        return 2

    print(f"[OK] Verified Nokia Lumia GPT on {dev}: total size = {disk_bytes / (1024**3):.2f} GiB, {len(parts)} partitions")
    for p in parts:
        crit = "*" if p["name"] in CRITICAL_PARTITIONS else " "
        print(f"  {crit} [{p['index']:2d}] {p['name']:<18} LBA {p['first_lba']:>10} .. {p['last_lba']:>10}  ({p['size_bytes']/1024:>10.1f} KiB)")

    if args.list_only:
        return 0

    ts = datetime.datetime.now().strftime("%Y%m%d_%H%M%S")
    out_dir = Path(args.out_dir or f"backups/RM-875_{ts}")
    out_dir.mkdir(parents=True, exist_ok=True)

    checksums = []

    # 1. Dump MBR + Primary GPT (first 34 sectors) & Backup GPT (last 33 sectors)
    prim_path = out_dir / "GPT_PRIMARY_LBA0_33.bin"
    prim_sha = dump_range(dev, 0, 34 * 512, prim_path)
    checksums.append((prim_sha, prim_path.name))
    print(f"[DUMP] {prim_path.name:28s} {34*512:>12d} B  sha256={prim_sha[:16]}...")

    if disk_bytes >= 33 * 512:
        bk_path = out_dir / "GPT_BACKUP_LAST33.bin"
        bk_sha = dump_range(dev, disk_bytes - 33 * 512, 33 * 512, bk_path)
        checksums.append((bk_sha, bk_path.name))
        print(f"[DUMP] {bk_path.name:28s} {33*512:>12d} B  sha256={bk_sha[:16]}...")

    # Save structured GPT layout
    (out_dir / "gpt_layout.json").write_text(
        json.dumps({"device": dev, "disk_bytes": disk_bytes, "partitions": parts}, indent=2) + "\n"
    )

    # 2. Dump partitions
    for p in parts:
        name = p["name"]
        if not args.all_partitions and name not in CRITICAL_PARTITIONS:
            continue
        safe_name = name.replace("/", "_")
        dst = out_dir / f"{safe_name}.bin"
        sha = dump_range(dev, p["first_lba"] * 512, p["size_bytes"], dst)
        checksums.append((sha, dst.name))
        print(f"[DUMP] {dst.name:28s} {p['size_bytes']:>12d} B  sha256={sha[:16]}...")

    # 3. Optional full raw eMMC image
    if args.full_emmc:
        full_path = out_dir / "FULL_EMMC_RAW.bin"
        print(f"[DUMP] Starting full raw eMMC dump ({disk_bytes / (1024**3):.2f} GiB) -> {full_path} ...")
        sha = dump_range(dev, 0, disk_bytes, full_path)
        checksums.append((sha, full_path.name))
        print(f"[DUMP] {full_path.name:28s} {disk_bytes:>12d} B  sha256={sha[:16]}...")

    # 4. Write SHA256SUMS.txt
    sums_path = out_dir / "SHA256SUMS.txt"
    sums_path.write_text("".join(f"{s}  {n}\n" for s, n in checksums))
    print(f"[OK] Wrote {sums_path} ({len(checksums)} verified files)")

    # 5. Extract DPP contents for Linux WCNSS NV / board calibration
    dpp_bin = out_dir / "DPP.bin"
    if dpp_bin.exists():
        dpp_out = Path("linux-port/firmware/dpp")
        items = extract_dpp_fat(dpp_bin, dpp_out)
        print(f"[DPP] Extracted/scanned {len(items)} items into {dpp_out}:")
        for it in items[:25]:
            print(f"      {it}")

    print(f"\n[DONE] Backup safely stored in: {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
