#!/usr/bin/env python3
"""
FFU (Full Flash Update) v1/v2 parser and partition unpacker for Nokia/Microsoft Lumia images.
Based on the WPinternals / lp-externals FFU specification.
"""

import argparse
import os
import struct
import sys
from typing import Dict, List, Optional, Tuple


SECTOR_SIZE = 512


def round_up(val: int, align: int) -> int:
    return ((val + align - 1) // align) * align


class FfuImage:
    def __init__(self, path: str):
        self.path = path
        self.file_size = os.path.getsize(path)
        self.f = open(path, "rb")
        self._parse_headers()
        self.partitions = self._parse_gpt()

    def close(self):
        self.f.close()

    def _read_at(self, off: int, size: int) -> bytes:
        self.f.seek(off)
        data = self.f.read(size)
        if len(data) != size:
            raise EOFError(f"Short read at 0x{off:x}: got {len(data)} of {size}")
        return data

    def _parse_headers(self):
        sec = self._read_at(0, 0x20)
        if sec[4:16] != b"SignedImage ":
            raise ValueError(f"Not a valid FFU SignedImage header: {sec[:16]!r}")
        sec_hdr_size = struct.unpack_from("<I", sec, 0x00)[0]
        self.chunk_size = struct.unpack_from("<I", sec, 0x10)[0] * 1024
        catalog_size = struct.unpack_from("<I", sec, 0x18)[0]
        hash_table_size = struct.unpack_from("<I", sec, 0x1C)[0]
        self.security_header_len = round_up(
            sec_hdr_size + catalog_size + hash_table_size, self.chunk_size
        )

        img = self._read_at(self.security_header_len, 0x1C)
        if img[4:16] != b"ImageFlash  ":
            raise ValueError(f"Missing ImageFlash header: {img[:16]!r}")
        img_hdr_size = struct.unpack_from("<I", img, 0x00)[0]
        manifest_size = struct.unpack_from("<I", img, 0x10)[0]
        self.manifest_bytes = self._read_at(
            self.security_header_len + img_hdr_size, manifest_size
        )
        self.image_header_len = round_up(img_hdr_size + manifest_size, self.chunk_size)

        store_off = self.security_header_len + self.image_header_len
        store_prefix = self._read_at(store_off, 248)
        self.platform_id = (
            store_prefix[0x0C : 0x0C + 192].decode("ascii", "replace").strip("\x00 ")
        )
        write_desc_count = struct.unpack_from("<I", store_prefix, 208)[0]
        write_desc_len = struct.unpack_from("<I", store_prefix, 212)[0]
        validate_desc_len = struct.unpack_from("<I", store_prefix, 220)[0]
        self.store_header_len = round_up(
            248 + write_desc_len + validate_desc_len, self.chunk_size
        )
        store = self._read_at(store_off, self.store_header_len)

        self.header_size = (
            self.security_header_len + self.image_header_len + self.store_header_len
        )

        # Parse write descriptors -> map disk chunk index -> ffu payload chunk index
        self.chunk_map: Dict[int, int] = {}
        entry_off = 248 + validate_desc_len
        ffu_chunk_idx = 0
        highest_chunk = 0
        for _ in range(write_desc_count):
            loc_count, chunk_count = struct.unpack_from("<II", store, entry_off)
            for i in range(loc_count):
                dam, chunk_idx = struct.unpack_from(
                    "<II", store, entry_off + 8 + i * 8
                )
                if dam == 0 and chunk_count > 0:
                    for c in range(chunk_count):
                        self.chunk_map[chunk_idx + c] = ffu_chunk_idx + c
                    if chunk_idx + chunk_count - 1 > highest_chunk:
                        highest_chunk = chunk_idx + chunk_count - 1
            entry_off += 8 + loc_count * 8
            ffu_chunk_idx += chunk_count

        self.total_ffu_chunks = ffu_chunk_idx
        self.highest_disk_chunk = highest_chunk
        self.sectors_per_chunk = self.chunk_size // SECTOR_SIZE

    def read_sectors(self, start_sector: int, sector_count: int) -> bytes:
        out = bytearray(sector_count * SECTOR_SIZE)
        start_byte = start_sector * SECTOR_SIZE
        end_byte = start_byte + sector_count * SECTOR_SIZE
        first_chunk = start_sector // self.sectors_per_chunk
        last_chunk = (start_sector + sector_count - 1) // self.sectors_per_chunk
        for c in range(first_chunk, last_chunk + 1):
            ffu_idx = self.chunk_map.get(c)
            if ffu_idx is None:
                continue
            chunk_disk_start = c * self.chunk_size
            copy_start = max(start_byte, chunk_disk_start)
            copy_end = min(end_byte, chunk_disk_start + self.chunk_size)
            if copy_start >= copy_end:
                continue
            src_off = (
                self.header_size
                + ffu_idx * self.chunk_size
                + (copy_start - chunk_disk_start)
            )
            dst_off = copy_start - start_byte
            length = copy_end - copy_start
            out[dst_off : dst_off + length] = self._read_at(src_off, length)
        return bytes(out)

    def dump_partition(self, name: str, out_path: str):
        part = self.partitions.get(name)
        if not part:
            raise KeyError(f"Partition not found: {name}")
        first_lba, last_lba = part["first_lba"], part["last_lba"]
        total_sectors = last_lba - first_lba + 1
        os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
        # Stream in 8 MiB batches to handle MainOS cleanly
        batch_sectors = (8 * 1024 * 1024) // SECTOR_SIZE
        with open(out_path, "wb") as out:
            cur = first_lba
            remaining = total_sectors
            while remaining > 0:
                n = min(batch_sectors, remaining)
                out.write(self.read_sectors(cur, n))
                cur += n
                remaining -= n
        return total_sectors * SECTOR_SIZE

    def _parse_gpt(self) -> Dict[str, Dict]:
        gpt_raw = self.read_sectors(1, 0x21)
        if gpt_raw[:8] != b"EFI PART":
            raise ValueError("Invalid GPT header in FFU")
        num_entries = struct.unpack_from("<I", gpt_raw, 80)[0]
        entry_size = struct.unpack_from("<I", gpt_raw, 84)[0]
        parts: Dict[str, Dict] = {}
        for i in range(num_entries):
            off = 512 + i * entry_size
            ent = gpt_raw[off : off + entry_size]
            if len(ent) < 128 or ent[:16] == b"\x00" * 16:
                continue
            type_guid = ent[:16].hex()
            first_lba, last_lba, attrs = struct.unpack_from("<QQQ", ent, 32)
            name = ent[56:128].decode("utf-16-le", "replace").rstrip("\x00")
            parts[name] = {
                "name": name,
                "first_lba": first_lba,
                "last_lba": last_lba,
                "size_bytes": (last_lba - first_lba + 1) * SECTOR_SIZE,
                "type_guid": type_guid,
                "attrs": attrs,
            }
        return parts


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect and unpack Lumia FFU images")
    ap.add_argument("ffu", help="Path to .ffu file")
    ap.add_argument("--list", action="store_true", help="List GPT partitions")
    ap.add_argument("--manifest", help="Write FFU manifest text to file")
    ap.add_argument(
        "--extract",
        nargs="+",
        help="Partition name(s) to extract (or ALL for all partitions)",
    )
    ap.add_argument("--outdir", default="extracted/partitions", help="Output directory")
    args = ap.parse_args()

    img = FfuImage(args.ffu)
    try:
        print(f"FFU: {args.ffu}")
        print(f"  Platform ID:  {img.platform_id}")
        print(f"  Chunk size:   {img.chunk_size} bytes")
        print(f"  Header size:  {img.header_size} bytes")
        print(f"  FFU chunks:   {img.total_ffu_chunks} (mapped disk chunks: {len(img.chunk_map)})")
        print(f"  Partitions:   {len(img.partitions)}")

        if args.manifest:
            os.makedirs(os.path.dirname(os.path.abspath(args.manifest)), exist_ok=True)
            with open(args.manifest, "wb") as mf:
                mf.write(img.manifest_bytes)
            print(f"Wrote manifest ({len(img.manifest_bytes)} bytes) to {args.manifest}")

        if args.list or (not args.extract and not args.manifest):
            print("\nPartitions:")
            for p in sorted(img.partitions.values(), key=lambda x: x["first_lba"]):
                kb = p["size_bytes"] / 1024.0
                mb = kb / 1024.0
                sz = f"{mb:8.2f} MiB" if mb >= 1.0 else f"{kb:8.1f} KiB"
                print(
                    f"  {p['name']:<16} LBA {p['first_lba']:>10} .. {p['last_lba']:>10}  ({sz})"
                )

        if args.extract:
            targets = (
                list(img.partitions.keys())
                if args.extract == ["ALL"]
                else args.extract
            )
            for name in targets:
                out_path = os.path.join(args.outdir, f"{name}.bin")
                nbytes = img.dump_partition(name, out_path)
                print(f"Extracted {name:<16} -> {out_path} ({nbytes} bytes)")
    finally:
        img.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
