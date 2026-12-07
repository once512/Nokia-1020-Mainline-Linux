#!/usr/bin/env python3
"""
Pure-Python Windows Registry Hive (regf) reader for analyzing Windows Phone
SYSTEM / SOFTWARE / DRIVERS hives from MainOS.
"""

import argparse
import re
import struct
import sys
from typing import Dict, Iterator, List, Optional, Tuple


HBIN_BASE = 0x1000

REG_TYPES = {
    0: "REG_NONE",
    1: "REG_SZ",
    2: "REG_EXPAND_SZ",
    3: "REG_BINARY",
    4: "REG_DWORD",
    5: "REG_DWORD_BE",
    6: "REG_LINK",
    7: "REG_MULTI_SZ",
    11: "REG_QWORD",
}


class RegHive:
    def __init__(self, path: str):
        with open(path, "rb") as f:
            self.data = f.read()
        if self.data[:4] != b"regf":
            raise ValueError(f"Not a regf registry hive: {path}")
        self.root_off = struct.unpack_from("<I", self.data, 0x24)[0]

    def _cell(self, rel_off: int) -> bytes:
        off = HBIN_BASE + rel_off
        if off < HBIN_BASE or off + 4 > len(self.data):
            return b""
        size = struct.unpack_from("<i", self.data, off)[0]
        if size >= 0:  # unallocated
            return b""
        size = -size
        return self.data[off + 4 : off + size]

    def _subkeys_of_list(self, list_off: int) -> List[int]:
        if list_off == 0xFFFFFFFF:
            return []
        cell = self._cell(list_off)
        if len(cell) < 4:
            return []
        sig = cell[:2]
        cnt = struct.unpack_from("<H", cell, 2)[0]
        res: List[int] = []
        if sig in (b"lf", b"lh"):
            for i in range(cnt):
                if 4 + i * 8 + 4 > len(cell):
                    break
                res.append(struct.unpack_from("<I", cell, 4 + i * 8)[0])
        elif sig == b"li":
            for i in range(cnt):
                if 4 + i * 4 + 4 > len(cell):
                    break
                res.append(struct.unpack_from("<I", cell, 4 + i * 4)[0])
        elif sig == b"ri":
            for i in range(cnt):
                if 4 + i * 4 + 4 > len(cell):
                    break
                sub_list = struct.unpack_from("<I", cell, 4 + i * 4)[0]
                res.extend(self._subkeys_of_list(sub_list))
        return res

    def _decode_value(self, vtype: int, raw: bytes) -> object:
        if vtype == 4 and len(raw) >= 4:
            return struct.unpack_from("<I", raw, 0)[0]
        if vtype == 5 and len(raw) >= 4:
            return struct.unpack_from(">I", raw, 0)[0]
        if vtype == 11 and len(raw) >= 8:
            return struct.unpack_from("<Q", raw, 0)[0]
        if vtype in (1, 2, 6):
            return raw.decode("utf-16-le", "replace").rstrip("\x00")
        if vtype == 7:
            parts = raw.decode("utf-16-le", "replace").split("\x00")
            return [p for p in parts if p]
        return raw.hex()

    def _read_vk(self, vk_off: int) -> Optional[Tuple[str, str, object]]:
        cell = self._cell(vk_off)
        if len(cell) < 20 or cell[:2] != b"vk":
            return None
        name_len = struct.unpack_from("<H", cell, 2)[0]
        data_len = struct.unpack_from("<I", cell, 4)[0]
        data_off = struct.unpack_from("<I", cell, 8)[0]
        vtype = struct.unpack_from("<I", cell, 12)[0]
        flags = struct.unpack_from("<H", cell, 16)[0]
        if name_len == 0:
            name = "(Default)"
        elif flags & 1:
            name = cell[20 : 20 + name_len].decode("latin1", "replace")
        else:
            name = cell[20 : 20 + name_len].decode("utf-16-le", "replace")

        if data_len & 0x80000000:
            actual_len = data_len & 0x7FFFFFFF
            raw = struct.pack("<I", data_off)[:actual_len]
        else:
            if data_off == 0xFFFFFFFF or data_len == 0:
                raw = b""
            else:
                dcell = self._cell(data_off)
                if len(dcell) >= 8 and dcell[:2] == b"db":
                    # Big data block
                    seg_cnt = struct.unpack_from("<H", dcell, 2)[0]
                    seg_list_off = struct.unpack_from("<I", dcell, 4)[0]
                    seg_list = self._cell(seg_list_off)
                    buf = bytearray()
                    for i in range(seg_cnt):
                        if i * 4 + 4 > len(seg_list):
                            break
                        so = struct.unpack_from("<I", seg_list, i * 4)[0]
                        buf.extend(self._cell(so))
                    raw = bytes(buf[:data_len])
                else:
                    raw = dcell[:data_len]
        tname = REG_TYPES.get(vtype, f"TYPE_{vtype}")
        return name, tname, self._decode_value(vtype, raw)

    def walk(self, nk_off: Optional[int] = None, prefix: str = "") -> Iterator[Tuple[str, List[Tuple[str, str, object]]]]:
        if nk_off is None:
            nk_off = self.root_off
        cell = self._cell(nk_off)
        if len(cell) < 76 or cell[:2] != b"nk":
            return
        flags = struct.unpack_from("<H", cell, 2)[0]
        subkey_cnt = struct.unpack_from("<I", cell, 20)[0]
        subkey_list = struct.unpack_from("<I", cell, 28)[0]
        val_cnt = struct.unpack_from("<I", cell, 36)[0]
        val_list = struct.unpack_from("<I", cell, 40)[0]
        name_len = struct.unpack_from("<H", cell, 72)[0]
        if flags & 0x20:
            name = cell[76 : 76 + name_len].decode("latin1", "replace")
        else:
            name = cell[76 : 76 + name_len].decode("utf-16-le", "replace")
        path = f"{prefix}\\{name}" if prefix else name

        vals = []
        if val_cnt and val_list != 0xFFFFFFFF:
            vcell = self._cell(val_list)
            for i in range(val_cnt):
                if i * 4 + 4 > len(vcell):
                    break
                vo = struct.unpack_from("<I", vcell, i * 4)[0]
                parsed = self._read_vk(vo)
                if parsed:
                    vals.append(parsed)
        yield path, vals

        if subkey_cnt and subkey_list != 0xFFFFFFFF:
            for sk in self._subkeys_of_list(subkey_list):
                yield from self.walk(sk, path)


def main() -> int:
    ap = argparse.ArgumentParser(description="Search/dump Windows Registry hive")
    ap.add_argument("hive", help="Path to hive file (e.g. SYSTEM, SOFTWARE)")
    ap.add_argument("--match", help="Regex filter on key path or value name/content (case-insensitive)")
    ap.add_argument("--prefix", help="Only dump keys under this path substring (case-insensitive)")
    ap.add_argument("--max-keys", type=int, default=500, help="Max keys to print")
    args = ap.parse_args()

    hive = RegHive(args.hive)
    rx = re.compile(args.match, re.IGNORECASE) if args.match else None
    pref = args.prefix.lower() if args.prefix else None
    printed = 0
    for path, vals in hive.walk():
        if pref and pref not in path.lower():
            continue
        if rx:
            hit = bool(rx.search(path))
            if not hit:
                for vn, vt, vv in vals:
                    if rx.search(vn) or rx.search(str(vv)[:512]):
                        hit = True
                        break
            if not hit:
                continue
        print(f"[{path}]")
        for vn, vt, vv in vals:
            s = str(vv)
            if len(s) > 200:
                s = s[:200] + f"... ({len(s)} chars)"
            print(f"  {vn} ({vt}) = {s}")
        printed += 1
        if printed >= args.max_keys:
            print(f"... truncated at {args.max_keys} keys")
            break
    return 0


if __name__ == "__main__":
    sys.exit(main())
