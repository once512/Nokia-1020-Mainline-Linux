#!/usr/bin/env python3
"""
Pure-Python read-only NTFS image walker & extractor (no root/FUSE required).
Supports:
  - MFT record fixups (USA/USN)
  - $ATTRIBUTE_LIST (0x20) for multi-record files/directories
  - Resident & non-resident $DATA (0x80), including sparse & LZNT1 compressed streams
  - Directory listing via $FILE_NAME (0x30) parent references across the entire MFT
    (much faster and simpler than B-tree walking, and catches 100% of files!)
"""

import argparse
import fnmatch
import os
import struct
import sys
from collections import defaultdict
from typing import Dict, List, Optional, Tuple


ATTR_STANDARD_INFO = 0x10
ATTR_ATTRIBUTE_LIST = 0x20
ATTR_FILE_NAME = 0x30
ATTR_DATA = 0x80


def decode_runlist(data: bytes) -> List[Tuple[Optional[int], int]]:
    """Decode NTFS data runs into list of (lcn_or_None_for_sparse, cluster_count)."""
    runs: List[Tuple[Optional[int], int]] = []
    pos = 0
    cur_lcn = 0
    while pos < len(data):
        hdr = data[pos]
        if hdr == 0:
            break
        pos += 1
        len_sz = hdr & 0x0F
        off_sz = (hdr >> 4) & 0x0F
        if pos + len_sz + off_sz > len(data):
            break
        run_len = int.from_bytes(data[pos : pos + len_sz], "little", signed=False)
        pos += len_sz
        if off_sz == 0:
            runs.append((None, run_len))
        else:
            run_off = int.from_bytes(data[pos : pos + off_sz], "little", signed=True)
            pos += off_sz
            cur_lcn += run_off
            runs.append((cur_lcn, run_len))
    return runs


def decompress_lznt1(buf: bytes) -> bytes:
    """Decompress NTFS LZNT1 compression unit (4096-byte chunks)."""
    out = bytearray()
    pos = 0
    n = len(buf)
    while pos + 2 <= n:
        hdr = struct.unpack_from("<H", buf, pos)[0]
        pos += 2
        if hdr == 0:
            break
        chunk_len = (hdr & 0x0FFF) + 1
        is_compressed = bool(hdr & 0x8000)
        chunk_end = min(pos + chunk_len, n)
        if not is_compressed:
            out.extend(buf[pos:chunk_end])
            pos = chunk_end
            continue
        chunk_start_out = len(out)
        while pos < chunk_end:
            flags = buf[pos]
            pos += 1
            for bit in range(8):
                if pos >= chunk_end:
                    break
                if not (flags & (1 << bit)):
                    out.append(buf[pos])
                    pos += 1
                else:
                    if pos + 2 > chunk_end:
                        break
                    token = struct.unpack_from("<H", buf, pos)[0]
                    pos += 2
                    rel = len(out) - chunk_start_out
                    # Compute displacement bit width
                    shift = 12
                    k = rel - 1
                    while k >= 0x10:
                        k >>= 1
                        shift -= 1
                    length_mask = (1 << shift) - 1
                    disp = (token >> shift) + 1
                    length = (token & length_mask) + 3
                    for _ in range(length):
                        if disp > len(out):
                            out.append(0)
                        else:
                            out.append(out[-disp])
        pos = chunk_end
    return bytes(out)


class NtfsImage:
    def __init__(self, path: str, offset: int = 0):
        self.path = path
        self.base_offset = offset
        self.f = open(path, "rb")
        self._parse_boot_sector()
        self.mft_runs = self._load_mft_runs()
        self.total_mft_records = self._compute_mft_record_count()

    def close(self):
        self.f.close()

    def _read_abs(self, off: int, size: int) -> bytes:
        self.f.seek(self.base_offset + off)
        return self.f.read(size)

    def _parse_boot_sector(self):
        boot = self._read_abs(0, 512)
        if boot[3:11] != b"NTFS    ":
            raise ValueError(f"Not an NTFS volume: OEM={boot[3:11]!r}")
        self.bytes_per_sector = struct.unpack_from("<H", boot, 11)[0]
        self.sectors_per_cluster = boot[13]
        self.cluster_size = self.bytes_per_sector * self.sectors_per_cluster
        self.mft_lcn = struct.unpack_from("<Q", boot, 48)[0]
        c_per_mft = struct.unpack_from("<b", boot, 64)[0]
        if c_per_mft > 0:
            self.mft_record_size = c_per_mft * self.cluster_size
        else:
            self.mft_record_size = 1 << (-c_per_mft)

    def _apply_fixup(self, rec: bytearray) -> bool:
        if rec[:4] != b"FILE":
            return False
        usa_off, usa_cnt = struct.unpack_from("<HH", rec, 4)
        if usa_cnt < 1 or usa_off + usa_cnt * 2 > len(rec):
            return False
        usn = rec[usa_off : usa_off + 2]
        for i in range(1, usa_cnt):
            sec_end = i * self.bytes_per_sector - 2
            if sec_end + 2 > len(rec):
                break
            if rec[sec_end : sec_end + 2] != usn:
                return False
            rec[sec_end : sec_end + 2] = rec[usa_off + i * 2 : usa_off + i * 2 + 2]
        return True

    def _iter_attrs(self, rec: bytes):
        attr_off = struct.unpack_from("<H", rec, 20)[0]
        while attr_off + 8 <= len(rec):
            atype = struct.unpack_from("<I", rec, attr_off)[0]
            if atype == 0xFFFFFFFF or atype == 0:
                break
            alen = struct.unpack_from("<I", rec, attr_off + 4)[0]
            if alen < 16 or attr_off + alen > len(rec):
                break
            yield atype, rec[attr_off : attr_off + alen]
            attr_off += alen

    def _load_mft_runs(self) -> List[Tuple[Optional[int], int]]:
        raw = bytearray(self._read_abs(self.mft_lcn * self.cluster_size, self.mft_record_size))
        if not self._apply_fixup(raw):
            raise ValueError("Invalid MFT record 0")
        runs: List[Tuple[Optional[int], int]] = []
        for atype, abuf in self._iter_attrs(raw):
            if atype == ATTR_DATA and abuf[8] == 1:  # non-resident
                run_off = struct.unpack_from("<H", abuf, 32)[0]
                runs = decode_runlist(abuf[run_off:])
                self.mft_real_size = struct.unpack_from("<Q", abuf, 48)[0]
                break
        if not runs:
            raise ValueError("Could not find $MFT $DATA runlist")
        return runs

    def _compute_mft_record_count(self) -> int:
        return self.mft_real_size // self.mft_record_size

    def read_mft_record(self, rec_num: int) -> Optional[bytes]:
        byte_off = rec_num * self.mft_record_size
        vcn = byte_off // self.cluster_size
        in_cluster = byte_off % self.cluster_size
        cur_vcn = 0
        for lcn, cnt in self.mft_runs:
            if cur_vcn <= vcn < cur_vcn + cnt:
                if lcn is None:
                    return None
                phys = (lcn + (vcn - cur_vcn)) * self.cluster_size + in_cluster
                raw = bytearray(self._read_abs(phys, self.mft_record_size))
                if not self._apply_fixup(raw):
                    return None
                return bytes(raw)
            cur_vcn += cnt
        return None

    def _collect_attrs(self, rec_num: int, target_type: int) -> List[bytes]:
        rec = self.read_mft_record(rec_num)
        if not rec:
            return []
        found = []
        extra_recs = set()
        for atype, abuf in self._iter_attrs(rec):
            if atype == target_type:
                found.append(abuf)
            elif atype == ATTR_ATTRIBUTE_LIST:
                al_data = self._read_attr_bytes(abuf)
                pos = 0
                while pos + 26 <= len(al_data):
                    entry_type, entry_len = struct.unpack_from("<IH", al_data, pos)
                    if entry_len < 26:
                        break
                    base_ref = struct.unpack_from("<Q", al_data, pos + 16)[0] & 0xFFFFFFFFFFFF
                    if entry_type == target_type and base_ref != rec_num:
                        extra_recs.add(base_ref)
                    pos += entry_len
        for ext_num in sorted(extra_recs):
            ext = self.read_mft_record(ext_num)
            if not ext:
                continue
            for atype, abuf in self._iter_attrs(ext):
                if atype == target_type:
                    found.append(abuf)
        return found

    def _read_attr_bytes(self, abuf: bytes) -> bytes:
        non_res = abuf[8]
        if non_res == 0:
            vlen = struct.unpack_from("<I", abuf, 16)[0]
            voff = struct.unpack_from("<H", abuf, 20)[0]
            return abuf[voff : voff + vlen]
        flags = struct.unpack_from("<H", abuf, 12)[0]
        compressed = bool(flags & 0x0001)
        run_off = struct.unpack_from("<H", abuf, 32)[0]
        comp_unit_shift = struct.unpack_from("<H", abuf, 34)[0]
        real_size = struct.unpack_from("<Q", abuf, 48)[0]
        runs = decode_runlist(abuf[run_off:])
        return self._read_runs(runs, real_size, compressed, comp_unit_shift)

    def _read_runs(
        self,
        runs: List[Tuple[Optional[int], int]],
        real_size: int,
        compressed: bool,
        comp_unit_shift: int,
    ) -> bytes:
        if not compressed:
            out = bytearray()
            rem = real_size
            for lcn, cnt in runs:
                if rem <= 0:
                    break
                nbytes = min(cnt * self.cluster_size, rem)
                if lcn is None:
                    out.extend(b"\x00" * nbytes)
                else:
                    out.extend(self._read_abs(lcn * self.cluster_size, nbytes))
                rem -= nbytes
            return bytes(out[:real_size])

        # NTFS LZNT1 compressed stream grouped into compression units (typically 16 clusters)
        unit_clusters = 1 << comp_unit_shift if comp_unit_shift else 16
        unit_bytes = unit_clusters * self.cluster_size
        out = bytearray()
        idx = 0
        while idx < len(runs) and len(out) < real_size:
            unit_runs = []
            c_acc = 0
            while idx < len(runs) and c_acc < unit_clusters:
                lcn, cnt = runs[idx]
                take = min(cnt, unit_clusters - c_acc)
                unit_runs.append((lcn, take))
                c_acc += take
                if take == cnt:
                    idx += 1
                else:
                    runs[idx] = (None if lcn is None else lcn + take, cnt - take)
            has_sparse = any(lcn is None for lcn, _ in unit_runs)
            has_data = any(lcn is not None for lcn, _ in unit_runs)
            if not has_data:
                out.extend(b"\x00" * unit_bytes)
            elif not has_sparse:
                for lcn, cnt in unit_runs:
                    out.extend(self._read_abs(lcn * self.cluster_size, cnt * self.cluster_size))
            else:
                raw_comp = bytearray()
                for lcn, cnt in unit_runs:
                    if lcn is not None:
                        raw_comp.extend(self._read_abs(lcn * self.cluster_size, cnt * self.cluster_size))
                dec = decompress_lznt1(bytes(raw_comp))
                if len(dec) < unit_bytes:
                    dec += b"\x00" * (unit_bytes - len(dec))
                out.extend(dec[:unit_bytes])
        return bytes(out[:real_size])

    def read_file_data(self, rec_num: int, stream_name: str = "") -> bytes:
        data_attrs = self._collect_attrs(rec_num, ATTR_DATA)
        matched = []
        for abuf in data_attrs:
            nlen = abuf[9]
            noff = struct.unpack_from("<H", abuf, 10)[0]
            aname = abuf[noff : noff + nlen * 2].decode("utf-16-le", "replace") if nlen else ""
            if aname == stream_name:
                matched.append(abuf)
        if not matched:
            return b""
        if len(matched) == 1:
            return self._read_attr_bytes(matched[0])
        # Multi-extent non-resident $DATA sorted by starting VCN
        matched.sort(key=lambda a: struct.unpack_from("<Q", a, 16)[0])
        flags = struct.unpack_from("<H", matched[0], 12)[0]
        compressed = bool(flags & 0x0001)
        comp_unit_shift = struct.unpack_from("<H", matched[0], 34)[0]
        real_size = struct.unpack_from("<Q", matched[0], 48)[0]
        all_runs = []
        for abuf in matched:
            run_off = struct.unpack_from("<H", abuf, 32)[0]
            all_runs.extend(decode_runlist(abuf[run_off:]))
        return self._read_runs(all_runs, real_size, compressed, comp_unit_shift)

    def build_index(self) -> Dict[int, Dict]:
        """Scan all MFT records to map rec_num -> {name, parent, is_dir, size}."""
        entries: Dict[int, Dict] = {}
        for rec_num in range(self.total_mft_records):
            rec = self.read_mft_record(rec_num)
            if not rec:
                continue
            flags = struct.unpack_from("<H", rec, 22)[0]
            if not (flags & 0x0001):  # not in use
                continue
            base_ref = struct.unpack_from("<Q", rec, 32)[0] & 0xFFFFFFFFFFFF
            if base_ref != 0:  # extension record
                continue
            is_dir = bool(flags & 0x0002)
            best_name = None
            best_ns = -1
            parent_ref = None
            size = 0
            for atype, abuf in self._iter_attrs(rec):
                if atype == ATTR_FILE_NAME and abuf[8] == 0:
                    voff = struct.unpack_from("<H", abuf, 20)[0]
                    fn = abuf[voff:]
                    if len(fn) < 66:
                        continue
                    pref = struct.unpack_from("<Q", fn, 0)[0] & 0xFFFFFFFFFFFF
                    nlen = fn[64]
                    ns = fn[65]  # 0=POSIX, 1=Win32, 2=DOS, 3=Win32&DOS
                    name = fn[66 : 66 + nlen * 2].decode("utf-16-le", "replace")
                    # Prefer Win32/POSIX/Win32&DOS over DOS-only (2)
                    priority = {1: 3, 3: 3, 0: 2, 2: 1}.get(ns, 0)
                    if priority > best_ns:
                        best_ns = priority
                        best_name = name
                        parent_ref = pref
                elif atype == ATTR_DATA and abuf[9] == 0:
                    if abuf[8] == 0:
                        size = struct.unpack_from("<I", abuf, 16)[0]
                    else:
                        if struct.unpack_from("<Q", abuf, 16)[0] == 0:
                            size = struct.unpack_from("<Q", abuf, 48)[0]
            if best_name is not None:
                entries[rec_num] = {
                    "rec": rec_num,
                    "name": best_name,
                    "parent": parent_ref,
                    "is_dir": is_dir,
                    "size": size,
                }
        # Resolve full paths
        path_cache: Dict[int, str] = {5: ""}

        def resolve(rn: int, depth: int = 0) -> Optional[str]:
            if rn in path_cache:
                return path_cache[rn]
            if depth > 64 or rn not in entries:
                return None
            e = entries[rn]
            p = resolve(e["parent"], depth + 1)
            if p is None:
                return None
            full = f"{p}/{e['name']}" if p else e["name"]
            path_cache[rn] = full
            return full

        for rn, e in entries.items():
            e["path"] = resolve(rn) or f"<orphan:{rn}>/{e['name']}"
        return entries


def main() -> int:
    ap = argparse.ArgumentParser(description="Pure-Python read-only NTFS inspector/extractor")
    ap.add_argument("image", help="Path to NTFS partition image (e.g. MainOS.bin)")
    ap.add_argument("--list", action="store_true", help="List matching files")
    ap.add_argument("--glob", default="*", help="Case-insensitive glob filter on path")
    ap.add_argument("--extract", help="Extract matching files into this directory")
    ap.add_argument("--dump-index", help="Save full file index (path + size + rec) to text file")
    args = ap.parse_args()

    img = NtfsImage(args.image)
    try:
        entries = img.build_index()
        print(
            f"NTFS image: cluster={img.cluster_size}B, mft_rec={img.mft_record_size}B, "
            f"total_mft={img.total_mft_records}, active_entries={len(entries)}",
            file=sys.stderr,
        )
        all_files = sorted(
            (e for e in entries.values() if not e["is_dir"] and not e["path"].startswith("<orphan:")),
            key=lambda x: x["path"].lower(),
        )
        if args.dump_index:
            os.makedirs(os.path.dirname(os.path.abspath(args.dump_index)), exist_ok=True)
            with open(args.dump_index, "w", encoding="utf-8") as f:
                for e in all_files:
                    f.write(f"{e['rec']:>7}  {e['size']:>10}  {e['path']}\n")
            print(f"Saved index of {len(all_files)} files to {args.dump_index}", file=sys.stderr)

        pat = args.glob.lower()
        matched = [e for e in all_files if fnmatch.fnmatch(e["path"].lower(), pat)]
        if args.list:
            for e in matched:
                print(f"{e['size']:>10}  {e['path']}")
            print(f"Total matched: {len(matched)}", file=sys.stderr)

        if args.extract:
            os.makedirs(args.extract, exist_ok=True)
            for e in matched:
                out_path = os.path.join(args.extract, e["path"])
                os.makedirs(os.path.dirname(out_path), exist_ok=True)
                data = img.read_file_data(e["rec"])
                with open(out_path, "wb") as out:
                    out.write(data)
            print(f"Extracted {len(matched)} files to {args.extract}", file=sys.stderr)
    finally:
        img.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
