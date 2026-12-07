#!/usr/bin/env python3
"""
ARM32 Windows PE/COFF (.sys / .dll) inspector for Lumia WP8.1 drivers.
Extracts sections, PDB debug info, exports, imports, and filtered ASCII/UTF-16LE strings.
"""

import argparse
import os
import re
import struct
import sys
from typing import Dict, List, Optional, Tuple


class PeFile:
    def __init__(self, path: str):
        self.path = path
        with open(path, "rb") as f:
            self.data = f.read()
        if self.data[:2] != b"MZ":
            raise ValueError(f"Not a PE file: {path}")
        pe_off = struct.unpack_from("<I", self.data, 0x3C)[0]
        if self.data[pe_off : pe_off + 4] != b"PE\x00\x00":
            raise ValueError(f"Missing PE signature: {path}")
        (
            self.machine,
            num_sections,
            self.timestamp,
            _,
            _,
            opt_size,
            self.chars,
        ) = struct.unpack_from("<HHIIIHH", self.data, pe_off + 4)
        opt_off = pe_off + 24
        self.magic = struct.unpack_from("<H", self.data, opt_off)[0]
        self.is_pe32plus = self.magic == 0x20B
        self.entry_rva = struct.unpack_from("<I", self.data, opt_off + 16)[0]
        if self.is_pe32plus:
            self.image_base = struct.unpack_from("<Q", self.data, opt_off + 24)[0]
            dd_off = opt_off + 112
        else:
            self.image_base = struct.unpack_from("<I", self.data, opt_off + 28)[0]
            dd_off = opt_off + 96
        num_rvas = struct.unpack_from("<I", self.data, dd_off - 4)[0]
        self.data_dirs: List[Tuple[int, int]] = []
        for i in range(min(num_rvas, 16)):
            rva, sz = struct.unpack_from("<II", self.data, dd_off + i * 8)
            self.data_dirs.append((rva, sz))

        sec_off = opt_off + opt_size
        self.sections: List[Dict] = []
        for i in range(num_sections):
            o = sec_off + i * 40
            name = self.data[o : o + 8].rstrip(b"\x00").decode("ascii", "replace")
            vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", self.data, o + 8)
            s_chars = struct.unpack_from("<I", self.data, o + 36)[0]
            self.sections.append(
                {
                    "name": name,
                    "vsize": vsize,
                    "vaddr": vaddr,
                    "rsize": rsize,
                    "rptr": rptr,
                    "chars": s_chars,
                }
            )

    def rva_to_off(self, rva: int) -> Optional[int]:
        for s in self.sections:
            span = max(s["vsize"], s["rsize"])
            if s["vaddr"] <= rva < s["vaddr"] + span:
                off = s["rptr"] + (rva - s["vaddr"])
                if off < len(self.data):
                    return off
        return None

    def read_cstr_rva(self, rva: int) -> str:
        off = self.rva_to_off(rva)
        if off is None:
            return ""
        end = self.data.find(b"\x00", off)
        if end < 0:
            end = min(off + 256, len(self.data))
        return self.data[off:end].decode("ascii", "replace")

    def pdb_paths(self) -> List[str]:
        if len(self.data_dirs) <= 6 or self.data_dirs[6][0] == 0:
            return []
        rva, sz = self.data_dirs[6]
        off = self.rva_to_off(rva)
        if off is None:
            return []
        out = []
        for i in range(0, sz, 28):
            if off + i + 28 > len(self.data):
                break
            dtype, dsize, _, ptr_raw = struct.unpack_from("<IIII", self.data, off + i + 12)
            if dtype == 2 and ptr_raw and ptr_raw + dsize <= len(self.data):
                blob = self.data[ptr_raw : ptr_raw + dsize]
                if blob[:4] == b"RSDS" and len(blob) > 24:
                    p = blob[24:].split(b"\x00", 1)[0].decode("utf-8", "replace")
                    out.append(p)
        return out

    def exports(self) -> List[Tuple[int, str, int]]:
        if not self.data_dirs or self.data_dirs[0][0] == 0:
            return []
        rva, _ = self.data_dirs[0]
        off = self.rva_to_off(rva)
        if off is None or off + 40 > len(self.data):
            return []
        num_funcs, num_names, addr_funcs, addr_names, addr_ords = struct.unpack_from(
            "<IIIII", self.data, off + 20
        )
        ord_base = struct.unpack_from("<I", self.data, off + 16)[0]
        fn_off = self.rva_to_off(addr_funcs)
        nm_off = self.rva_to_off(addr_names)
        or_off = self.rva_to_off(addr_ords)
        if fn_off is None or nm_off is None or or_off is None:
            return []
        res = []
        for i in range(num_names):
            name_rva = struct.unpack_from("<I", self.data, nm_off + i * 4)[0]
            ord_idx = struct.unpack_from("<H", self.data, or_off + i * 2)[0]
            func_rva = struct.unpack_from("<I", self.data, fn_off + ord_idx * 4)[0]
            res.append((ord_base + ord_idx, self.read_cstr_rva(name_rva), func_rva))
        return res

    def imports(self) -> Dict[str, List[str]]:
        if len(self.data_dirs) <= 1 or self.data_dirs[1][0] == 0:
            return {}
        rva, _ = self.data_dirs[1]
        off = self.rva_to_off(rva)
        if off is None:
            return {}
        res: Dict[str, List[str]] = {}
        while off + 20 <= len(self.data):
            orig_thunk, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", self.data, off)
            if name_rva == 0 and first_thunk == 0:
                break
            dll = self.read_cstr_rva(name_rva)
            thunk_rva = orig_thunk or first_thunk
            toff = self.rva_to_off(thunk_rva)
            funcs = []
            if toff is not None:
                step = 8 if self.is_pe32plus else 4
                fmt = "<Q" if self.is_pe32plus else "<I"
                ord_bit = (1 << 63) if self.is_pe32plus else (1 << 31)
                while toff + step <= len(self.data):
                    val = struct.unpack_from(fmt, self.data, toff)[0]
                    if val == 0:
                        break
                    if val & ord_bit:
                        funcs.append(f"ORD#{val & 0xFFFF}")
                    else:
                        funcs.append(self.read_cstr_rva((val & 0x7FFFFFFF) + 2))
                    toff += step
            res[dll] = funcs
            off += 20
        return res

    def strings(self, min_len: int = 5) -> List[str]:
        seen = set()
        out = []
        for m in re.finditer(rb"[\x20-\x7e]{%d,}" % min_len, self.data):
            s = m.group(0).decode("ascii")
            if s not in seen:
                seen.add(s)
                out.append(s)
        for m in re.finditer(rb"(?:[\x20-\x7e]\x00){%d,}" % min_len, self.data):
            s = m.group(0).decode("utf-16-le")
            if s not in seen:
                seen.add(s)
                out.append(s)
        return out


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect ARM32 Windows PE drivers/DLLs")
    ap.add_argument("files", nargs="+", help="PE files to inspect")
    ap.add_argument("--strings", help="Regex filter on strings to print")
    ap.add_argument("--imports", action="store_true", help="Show imported DLLs and symbols")
    ap.add_argument("--exports", action="store_true", help="Show exported symbols")
    ap.add_argument("--max-strings", type=int, default=120)
    args = ap.parse_args()

    rx = re.compile(args.strings, re.IGNORECASE) if args.strings else None
    for p in args.files:
        try:
            pe = PeFile(p)
        except Exception as e:
            print(f"[SKIP] {p}: {e}")
            continue
        print(f"=== {os.path.basename(p)} (machine=0x{pe.machine:04x}, base=0x{pe.image_base:x}, size={len(pe.data)}) ===")
        pdbs = pe.pdb_paths()
        if pdbs:
            print("  PDB:", ", ".join(pdbs))
        print("  Sections:", ", ".join(f"{s['name']}(va=0x{s['vaddr']:x},sz=0x{s['vsize']:x})" for s in pe.sections))
        if args.exports:
            exps = pe.exports()
            print(f"  Exports ({len(exps)}):", ", ".join(n for _, n, _ in exps[:60]))
        if args.imports:
            imps = pe.imports()
            for dll, fns in imps.items():
                print(f"  Import {dll} ({len(fns)}): {', '.join(fns[:30])}")
        if rx:
            hits = [s for s in pe.strings() if rx.search(s)]
            print(f"  String hits ({len(hits)}):")
            for s in hits[: args.max_strings]:
                print(f"    {s[:200]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
