#!/usr/bin/env python3
"""
ARM32 Thumb-2 Windows PE (.sys / .dll) disassembler with:
  - Automatic function boundary markers from PE .pdata (ARMv7 runtime function table)
  - IAT import symbol annotation
  - Literal-pool & movw/movt string/data cross-reference annotations
Uses /usr/bin/arm-none-eabi-objdump under the hood.
"""

import argparse
import os
import re
import struct
import subprocess
import sys
import tempfile
from typing import Dict, List, Optional, Tuple

from pe_inspect import PeFile


def parse_iat_map(pe: PeFile) -> Dict[int, str]:
    """Map IAT slot VA -> 'dll!func'."""
    iat: Dict[int, str] = {}
    if len(pe.data_dirs) <= 1 or pe.data_dirs[1][0] == 0:
        return iat
    off = pe.rva_to_off(pe.data_dirs[1][0])
    if off is None:
        return iat
    while off + 20 <= len(pe.data):
        orig_thunk, _, _, name_rva, first_thunk = struct.unpack_from("<IIIII", pe.data, off)
        if name_rva == 0 and first_thunk == 0:
            break
        dll = pe.read_cstr_rva(name_rva)
        src_rva = orig_thunk or first_thunk
        soff = pe.rva_to_off(src_rva)
        idx = 0
        if soff is not None:
            while soff + 4 <= len(pe.data):
                val = struct.unpack_from("<I", pe.data, soff)[0]
                if val == 0:
                    break
                if val & 0x80000000:
                    fn = f"ORD#{val & 0xFFFF}"
                else:
                    fn = pe.read_cstr_rva((val & 0x7FFFFFFF) + 2)
                iat[pe.image_base + first_thunk + idx * 4] = f"{dll}!{fn}"
                soff += 4
                idx += 1
        off += 20
    return iat


def parse_pdata_funcs(pe: PeFile) -> Dict[int, int]:
    """Return map of func_va -> func_len from ARM32 .pdata (8 bytes/entry: BeginRVA, UnwindInfo)."""
    funcs: Dict[int, int] = {}
    if len(pe.data_dirs) <= 3 or pe.data_dirs[3][0] == 0:
        return funcs
    rva, sz = pe.data_dirs[3]
    off = pe.rva_to_off(rva)
    if off is None:
        return funcs
    for i in range(0, sz, 8):
        if off + i + 8 > len(pe.data):
            break
        begin_rva, unwind = struct.unpack_from("<II", pe.data, off + i)
        if begin_rva == 0:
            continue
        va = pe.image_base + (begin_rva & ~1)
        # Compact pdata stores FunctionLength (in 16-bit halfwords) in bits [2..12] when Flag != 0
        flag = unwind & 3
        flen = ((unwind >> 2) & 0x7FF) * 2 if flag != 0 else 0
        funcs[va] = flen
    return funcs


def try_read_string_at_va(pe: PeFile, va: int) -> Optional[str]:
    if va < pe.image_base:
        return None
    rva = va - pe.image_base
    off = pe.rva_to_off(rva)
    if off is None or off >= len(pe.data) - 3:
        return None
    # Check ASCII string
    chunk = pe.data[off : off + 128]
    end = chunk.find(b"\x00")
    if end >= 4 and all(32 <= b < 127 or b in (9, 10, 13) for b in chunk[:end]):
        return repr(chunk[:end].decode("ascii"))
    # Check UTF-16LE string
    chars = []
    for i in range(0, min(len(chunk) - 1, 160), 2):
        lo, hi = chunk[i], chunk[i + 1]
        if lo == 0 and hi == 0:
            break
        if hi == 0 and (32 <= lo < 127 or lo in (9, 10, 13)):
            chars.append(chr(lo))
        else:
            chars = []
            break
    if len(chars) >= 4:
        return "L" + repr("".join(chars))
    return None


def disassemble_section(pe: PeFile, sec_name: str, iat: Dict[int, str], funcs: Dict[int, int]) -> List[str]:
    sec = next((s for s in pe.sections if s["name"] == sec_name), None)
    if not sec:
        return []
    raw = pe.data[sec["rptr"] : sec["rptr"] + sec["rsize"]]
    vma = pe.image_base + sec["vaddr"]
    with tempfile.NamedTemporaryFile(delete=False) as tf:
        tf.write(raw)
        tmp_path = tf.name
    try:
        cmd = [
            "arm-none-eabi-objdump",
            "-D",
            "-b",
            "binary",
            "-m",
            "arm",
            "-M",
            "force-thumb",
            f"--adjust-vma=0x{vma:x}",
            tmp_path,
        ]
        res = subprocess.run(cmd, capture_output=True, text=True, check=True)
    finally:
        os.unlink(tmp_path)

    out_lines: List[str] = [f"; === SECTION {sec_name} (VA 0x{vma:x}, size 0x{sec['vsize']:x}) ==="]
    # Track movw/movt pairs per register to annotate constants & strings!
    reg_lo: Dict[str, int] = {}
    for line in res.stdout.splitlines():
        m = re.match(r"^\s*([0-9a-f]+):\s+([0-9a-f ]+)\t(.*)$", line)
        if not m:
            continue
        addr = int(m.group(1), 16)
        insn = m.group(3)
        if addr in funcs:
            out_lines.append(f"\n; --- SUB_0x{addr:08x} (pdata_len=0x{funcs[addr]:x}) ---")
        note = []
        # Check movw / movt
        mw = re.search(r"movw\s+(r\d+|ip|lr|sb|sl|fp),\s+#(\d+)", insn)
        if mw:
            reg_lo[mw.group(1)] = int(mw.group(2)) & 0xFFFF
        mt = re.search(r"movt\s+(r\d+|ip|lr|sb|sl|fp),\s+#(\d+)", insn)
        if mt:
            rname = mt.group(1)
            hi = int(mt.group(2)) & 0xFFFF
            if rname in reg_lo:
                val = (hi << 16) | reg_lo[rname]
                if val in iat:
                    note.append(f"IAT:{iat[val]}")
                else:
                    s = try_read_string_at_va(pe, val)
                    if s:
                        note.append(f"STR(0x{val:x})={s}")
                    else:
                        note.append(f"CONST=0x{val:08x}")
        # Check literal pool comment from objdump: @ (0x40xxxx) or ; 0x40xxxx
        lm = re.search(r"(?:@\s*\(|;\s*)0x([0-9a-f]+)", insn)
        if lm and "ldr" in insn:
            pool_va = int(lm.group(1), 16)
            poff = pe.rva_to_off(pool_va - pe.image_base)
            if poff is not None and poff + 4 <= len(pe.data):
                val = struct.unpack_from("<I", pe.data, poff)[0]
                if val in iat:
                    note.append(f"IAT:{iat[val]}")
                else:
                    s = try_read_string_at_va(pe, val)
                    if s:
                        note.append(f"POOL(0x{val:x})={s}")
                    else:
                        note.append(f"POOL=0x{val:08x}")
        if note:
            out_lines.append(f"{line}   ;; {' | '.join(note)}")
        else:
            out_lines.append(line)
    return out_lines


def main() -> int:
    ap = argparse.ArgumentParser(description="Disassemble ARM32 Thumb-2 Windows PE driver")
    ap.add_argument("pe", help="Path to .sys or .dll")
    ap.add_argument("-o", "--out", help="Output .asm file")
    ap.add_argument("--sections", nargs="+", default=[".text", "PAGE", "INIT"])
    args = ap.parse_args()

    pe = PeFile(args.pe)
    iat = parse_iat_map(pe)
    funcs = parse_pdata_funcs(pe)
    lines = [
        f"; PE: {args.pe} (base=0x{pe.image_base:x}, entry=0x{pe.image_base + pe.entry_rva:x}, funcs={len(funcs)})",
        f"; PDB: {', '.join(pe.pdb_paths())}",
        "",
    ]
    for s in args.sections:
        lines.extend(disassemble_section(pe, s, iat, funcs))
    text = "\n".join(lines) + "\n"
    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w", encoding="utf-8") as f:
            f.write(text)
        print(f"Wrote {len(lines)} lines ({len(funcs)} functions) -> {args.out}")
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
