#!/usr/bin/env python3
"""
Lumia ACPI (.dsl) analyzer and raw ACPI resource template decoder.
Parses iasl-decompiled DSDT/SSDT files to extract:
  - Complete device tree (_HID, _UID, _DEP, memory/IRQ/GPIO/I2C/SPI/UART resources)
  - Decoded raw Buffer() resource templates (GPIO 0x8C, SerialBus 0x8E, VendorLong 0x84)
  - Embedded PCFG display panel XML from GPU0._ROM
"""

import argparse
import os
import re
import struct
import sys
from typing import Dict, List, Optional, Tuple


def extract_pcfg_xml(dsl_text: str) -> Optional[str]:
    m = re.search(r"Name\s*\(PCFG,\s*Buffer\s*\([^)]*\)\s*\{([^}]*)\}\)", dsl_text, re.S)
    if not m:
        return None
    body = m.group(1)
    # Strip C-style /* ... */ and // comments
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    body = re.sub(r"//.*", "", body)
    hex_bytes = re.findall(r"0x([0-9A-Fa-f]{2})", body)
    raw = bytes(int(h, 16) for h in hex_bytes)
    return raw.decode("utf-8", errors="replace").rstrip("\x00")


def decode_resource_bytes(buf: bytes) -> List[str]:
    """Decode ACPI Large Resource descriptors from raw byte buffer."""
    out: List[str] = []
    pos = 0
    n = len(buf)
    while pos < n:
        tag = buf[pos]
        if tag == 0x79:  # EndTag
            break
        if tag & 0x80:  # Large resource
            if pos + 3 > n:
                break
            length = struct.unpack_from("<H", buf, pos + 1)[0]
            payload = buf[pos + 3 : pos + 3 + length]
            pos += 3 + length
            if tag == 0x8C and len(payload) >= 20:
                # GPIO Connection Descriptor
                rev, conn_type, gen_flags, int_flags, pin_cfg, drive_str, debounce, pin_tbl_off, res_idx, res_name_off, vend_off, vend_len = struct.unpack_from(
                    "<BBHHBHHHBBHH", payload, 0
                )
                # Offsets in ACPI spec are relative to descriptor start (tag byte = 0), so -3 into payload
                p_off = pin_tbl_off - 3
                rn_off = res_name_off - 3
                v_off = vend_off - 3
                pins = []
                if 0 <= p_off < rn_off <= len(payload):
                    for o in range(p_off, rn_off, 2):
                        if o + 2 <= len(payload):
                            pins.append(struct.unpack_from("<H", payload, o)[0])
                res_name = ""
                if 0 <= rn_off < len(payload):
                    end = payload.find(b"\x00", rn_off)
                    if end < 0:
                        end = len(payload)
                    res_name = payload[rn_off:end].decode("ascii", "replace")
                ctype = {0: "GpioInt", 1: "GpioIo"}.get(conn_type, f"GpioType{conn_type}")
                pull = {0: "Default", 1: "PullUp", 2: "PullDown", 3: "NoPull"}.get(pin_cfg, f"Pull{pin_cfg}")
                if conn_type == 0:
                    mode = "Edge" if (int_flags & 1) else "Level"
                    pol = {0: "ActiveHigh", 1: "ActiveLow", 2: "ActiveBoth"}.get((int_flags >> 1) & 3, "?")
                    wake = ",Wake" if (int_flags & 0x10) else ""
                    detail = f"{mode},{pol},{pull}{wake}"
                else:
                    io_res = {0: "InOut", 1: "InOnly", 2: "OutOnly", 3: "OutPreserve"}.get(int_flags & 3, "?")
                    detail = f"{io_res},{pull}"
                out.append(f"{ctype}({res_name} pins={pins} [{detail}] drv={drive_str} deb={debounce})")
            elif tag == 0x8E and len(payload) >= 9:
                # GenericSerialBus Connection Descriptor
                rev, res_idx, bus_type, gen_flags, type_flags, type_rev, type_data_len = struct.unpack_from(
                    "<BBBBHBH", payload, 0
                )
                tdata = payload[9 : 9 + type_data_len]
                rn_off = 9 + type_data_len
                end = payload.find(b"\x00", rn_off) if rn_off < len(payload) else len(payload)
                res_name = payload[rn_off:end].decode("ascii", "replace") if rn_off < len(payload) else ""
                if bus_type == 1 and len(tdata) >= 6:  # I2C
                    speed, addr = struct.unpack_from("<IH", tdata, 0)
                    out.append(f"I2cSerialBus({res_name} addr=0x{addr:02x} speed={speed}Hz)")
                elif bus_type == 2 and len(tdata) >= 9:  # SPI
                    speed = struct.unpack_from("<I", tdata, 0)[0]
                    cs = struct.unpack_from("<H", tdata, 7)[0] if len(tdata) >= 9 else 0
                    out.append(f"SpiSerialBus({res_name} cs={cs} speed={speed}Hz)")
                elif bus_type == 3 and len(tdata) >= 4:  # UART
                    baud = struct.unpack_from("<I", tdata, 0)[0]
                    out.append(f"UartSerialBus({res_name} baud={baud})")
                else:
                    out.append(f"SerialBus(type={bus_type} {res_name} data={tdata.hex()})")
            elif tag == 0x86 and len(payload) >= 9:
                base, size = struct.unpack_from("<II", payload, 1)
                out.append(f"Memory32Fixed(0x{base:08x}, len=0x{size:x})")
            elif tag == 0x89 and len(payload) >= 6:
                flags, cnt = struct.unpack_from("<BB", payload, 0)
                irqs = [struct.unpack_from("<I", payload, 2 + i * 4)[0] for i in range(cnt) if 2 + (i + 1) * 4 <= len(payload)]
                out.append(f"Interrupt(flags=0x{flags:02x} irqs={irqs})")
            elif tag == 0x84:
                out.append(f"VendorLong(len={len(payload)} hex={payload[:24].hex()}{'...' if len(payload)>24 else ''})")
            else:
                out.append(f"LargeDesc(0x{tag:02x} len={len(payload)})")
        else:
            # Small resource
            length = tag & 0x07
            pos += 1 + length
    return out


def parse_devices(dsl_text: str) -> List[Dict]:
    """Extract Device (...) blocks with brace matching and parse metadata + resources."""
    devices: List[Dict] = []
    for m in re.finditer(r"\bDevice\s*\(([^)]+)\)\s*\{", dsl_text):
        name = m.group(1).strip()
        start = m.end()
        depth = 1
        i = start
        n = len(dsl_text)
        while i < n and depth > 0:
            ch = dsl_text[i]
            if ch == "{":
                depth += 1
            elif ch == "}":
                depth -= 1
            i += 1
        body = dsl_text[start : i - 1]
        line_no = dsl_text.count("\n", 0, m.start()) + 1

        # Remove nested Device blocks for top-level property extraction of this device
        own_body = []
        j = 0
        while j < len(body):
            nm = re.search(r"\bDevice\s*\([^)]+\)\s*\{", body[j:])
            if not nm:
                own_body.append(body[j:])
                break
            own_body.append(body[j : j + nm.start()])
            k = j + nm.end()
            d = 1
            while k < len(body) and d > 0:
                if body[k] == "{":
                    d += 1
                elif body[k] == "}":
                    d -= 1
                k += 1
            j = k
        own = "".join(own_body)

        hid = re.search(r'Name\s*\(_HID,\s*"([^"]+)"\)', own)
        cid = re.search(r'Name\s*\(_CID,\s*"([^"]+)"\)', own)
        uid = re.search(r"Name\s*\(_UID,\s*([^)]+)\)", own)
        dep = re.search(r"Name\s*\(_DEP,\s*Package\s*\([^)]*\)\s*\{([^}]*)\}\)", own, re.S)

        res_list: List[str] = []
        # 1. Decoded standard iasl ResourceTemplate entries
        for pat, fmt in [
            (r"Memory32Fixed\s*\([^,]+,\s*(0x[0-9A-Fa-f]+),\s*(0x[0-9A-Fa-f]+)", "Mem32({0}, {1})"),
            (r"Interrupt\s*\([^)]*\)\s*\{\s*(0x[0-9A-Fa-f]+)", "IRQ({0})"),
            (r"I2cSerialBus(?:V2)?\s*\(\s*(0x[0-9A-Fa-f]+),\s*[^,]+,\s*(0x[0-9A-Fa-f]+),\s*[^,]+,\s*\"([^\"]+)\"", "I2C({2} addr={0} spd={1})"),
            (r"SpiSerialBus(?:V2)?\s*\(\s*(0x[0-9A-Fa-f]+),[^,]+,[^,]+,[^,]+,[^,]+,\s*(0x[0-9A-Fa-f]+),[^,]+,[^,]+,\s*\"([^\"]+)\"", "SPI({2} cs={0} spd={1})"),
            (r"GpioInt\s*\(([^)]+)\)\s*\{\s*(0x[0-9A-Fa-f]+)\s*\}", "GpioInt({0} pin={1})"),
            (r"GpioIo\s*\(([^)]+)\)\s*\{\s*(0x[0-9A-Fa-f]+)\s*\}", "GpioIo({0} pin={1})"),
        ]:
            for rm in re.finditer(pat, own, re.S):
                gs = [re.sub(r"\s+", " ", g.strip()) for g in rm.groups()]
                res_list.append(fmt.format(*gs))

        # 2. Raw Buffer(...) inside _CRS / RBUF / R0 / etc. (often used by MSFT compiler)
        for bm in re.finditer(r"Buffer\s*\([^)]*\)\s*\{([^}]*)\}", own, re.S):
            raw_txt = re.sub(r"/\*.*?\*/", "", bm.group(1), flags=re.S)
            raw_txt = re.sub(r"//.*", "", raw_txt)
            hb = re.findall(r"0x([0-9A-Fa-f]{2})", raw_txt)
            if len(hb) >= 10:
                rb = bytes(int(h, 16) for h in hb)
                if rb[0] in (0x84, 0x86, 0x89, 0x8C, 0x8E):
                    res_list.extend(decode_resource_bytes(rb))

        # Deduplicate preserving order
        seen = set()
        dedup_res = []
        for r in res_list:
            if r not in seen:
                seen.add(r)
                dedup_res.append(r)

        devices.append(
            {
                "name": name,
                "line": line_no,
                "hid": hid.group(1) if hid else "",
                "cid": cid.group(1) if cid else "",
                "uid": uid.group(1).strip() if uid else "",
                "dep": re.sub(r"\s+", " ", dep.group(1).strip()) if dep else "",
                "resources": dedup_res,
            }
        )
    return devices


def main() -> int:
    ap = argparse.ArgumentParser(description="Analyze Lumia ACPI .dsl files")
    ap.add_argument("dsl", nargs="+", help="Decompiled .dsl file(s)")
    ap.add_argument("--pcfg-out", help="If PCFG XML is found, save it here")
    ap.add_argument("--out", help="Write summary report to this file")
    args = ap.parse_args()

    lines: List[str] = []
    for path in args.dsl:
        text = open(path, "r", encoding="utf-8", errors="replace").read()
        if args.pcfg_out:
            xml = extract_pcfg_xml(text)
            if xml:
                os.makedirs(os.path.dirname(os.path.abspath(args.pcfg_out)), exist_ok=True)
                with open(args.pcfg_out, "w", encoding="utf-8") as xf:
                    xf.write(xml)
                print(f"Extracted PCFG XML ({len(xml)} chars) -> {args.pcfg_out}", file=sys.stderr)

        devs = parse_devices(text)
        lines.append(f"=== {os.path.basename(path)} ({len(devs)} Device blocks) ===")
        for d in devs:
            hdr = f"L{d['line']:>5}  {d['name']:<8}  HID={d['hid'] or '-':<24}"
            if d["cid"]:
                hdr += f" CID={d['cid']}"
            if d["uid"]:
                hdr += f" UID={d['uid']}"
            if d["dep"]:
                hdr += f" DEP=[{d['dep']}]"
            lines.append(hdr)
            for r in d["resources"]:
                lines.append(f"         -> {r}")
        lines.append("")

    report = "\n".join(lines)
    if args.out:
        os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
        with open(args.out, "w", encoding="utf-8") as of:
            of.write(report)
        print(f"Wrote ACPI summary ({len(lines)} lines) -> {args.out}", file=sys.stderr)
    else:
        print(report)
    return 0


if __name__ == "__main__":
    sys.exit(main())
