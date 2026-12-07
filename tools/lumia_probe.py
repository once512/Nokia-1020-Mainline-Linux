#!/usr/bin/env python3
"""
Read-only probe utility for Nokia/Microsoft Lumia devices over USB (libusb-1.0).

Supports:
  1. Normal Mode (VID 0421:0661) via Nokia Care Suite JSON-RPC 2.0 (strictly read-only queries)
  2. UEFI BootMgr / FlashApp / PhoneInfoApp Mode (VID 0421:066e / 0714) via NOK* read-only queries
     (NOKD stay-awake, NOKV identify, NOKT GPT dump, NOKXFR flash params, NOKXPH phone-info vars)

No destructive/write/flash commands are implemented in this script.
"""

import argparse
import ctypes
import ctypes.util
import glob
import json
import os
import struct
import sys
import time
from typing import Dict, List, Optional, Tuple


# --- libusb-1.0 minimal ctypes bindings ---
LIBUSB_PATH = ctypes.util.find_library("usb-1.0") or "libusb-1.0.so.0"
libusb = ctypes.CDLL(LIBUSB_PATH)

libusb.libusb_init.argtypes = [ctypes.POINTER(ctypes.c_void_p)]
libusb.libusb_init.restype = ctypes.c_int

libusb.libusb_exit.argtypes = [ctypes.c_void_p]
libusb.libusb_exit.restype = None

libusb.libusb_open_device_with_vid_pid.argtypes = [
    ctypes.c_void_p,
    ctypes.c_uint16,
    ctypes.c_uint16,
]
libusb.libusb_open_device_with_vid_pid.restype = ctypes.c_void_p

libusb.libusb_get_device.argtypes = [ctypes.c_void_p]
libusb.libusb_get_device.restype = ctypes.c_void_p

libusb.libusb_get_bus_number.argtypes = [ctypes.c_void_p]
libusb.libusb_get_bus_number.restype = ctypes.c_uint8

libusb.libusb_get_device_address.argtypes = [ctypes.c_void_p]
libusb.libusb_get_device_address.restype = ctypes.c_uint8

libusb.libusb_close.argtypes = [ctypes.c_void_p]
libusb.libusb_close.restype = None

libusb.libusb_kernel_driver_active.argtypes = [ctypes.c_void_p, ctypes.c_int]
libusb.libusb_kernel_driver_active.restype = ctypes.c_int

libusb.libusb_detach_kernel_driver.argtypes = [ctypes.c_void_p, ctypes.c_int]
libusb.libusb_detach_kernel_driver.restype = ctypes.c_int

libusb.libusb_claim_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
libusb.libusb_claim_interface.restype = ctypes.c_int

libusb.libusb_release_interface.argtypes = [ctypes.c_void_p, ctypes.c_int]
libusb.libusb_release_interface.restype = ctypes.c_int

libusb.libusb_bulk_transfer.argtypes = [
    ctypes.c_void_p,
    ctypes.c_ubyte,
    ctypes.c_char_p,
    ctypes.c_int,
    ctypes.POINTER(ctypes.c_int),
    ctypes.c_uint,
]
libusb.libusb_bulk_transfer.restype = ctypes.c_int

libusb.libusb_error_name.argtypes = [ctypes.c_int]
libusb.libusb_error_name.restype = ctypes.c_char_p

LIBUSB_SUCCESS = 0
LIBUSB_ERROR_TIMEOUT = -7
LIBUSB_ERROR_NO_DEVICE = -4


def err_str(rc: int) -> str:
    name = libusb.libusb_error_name(rc)
    return f"{name.decode('ascii', 'replace')} ({rc})" if name else str(rc)


def read_sysfs_hex(path: str) -> Optional[int]:
    try:
        with open(path, "r", encoding="utf-8") as f:
            return int(f.read().strip(), 16)
    except Exception:
        return None


def read_sysfs_dec(path: str) -> Optional[int]:
    try:
        with open(path, "r", encoding="utf-8") as f:
            return int(f.read().strip(), 10)
    except Exception:
        return None


def discover_bulk_interfaces(bus: int, addr: int) -> List[Tuple[int, int, int, int]]:
    """
    Returns list of (interface_number, interface_class, ep_in, ep_out)
    for the USB device at (bus, addr) by reading /sys/bus/usb/devices.
    """
    results: List[Tuple[int, int, int, int]] = []
    dev_dir = None
    for candidate in glob.glob("/sys/bus/usb/devices/*"):
        if ":" in os.path.basename(candidate):
            continue
        b = read_sysfs_dec(os.path.join(candidate, "busnum"))
        a = read_sysfs_dec(os.path.join(candidate, "devnum"))
        if b == bus and a == addr:
            dev_dir = candidate
            break
    if not dev_dir:
        return results

    dev_name = os.path.basename(dev_dir)
    for iface_dir in sorted(glob.glob(f"{dev_dir}/{dev_name}:*")):
        if_num = read_sysfs_hex(os.path.join(iface_dir, "bInterfaceNumber"))
        if_cls = read_sysfs_hex(os.path.join(iface_dir, "bInterfaceClass"))
        if if_num is None or if_cls is None:
            continue
        ep_in = None
        ep_out = None
        for ep_dir in sorted(glob.glob(f"{iface_dir}/ep_*")):
            ep_addr = read_sysfs_hex(os.path.join(ep_dir, "bEndpointAddress"))
            ep_attr = read_sysfs_hex(os.path.join(ep_dir, "bmAttributes"))
            if ep_addr is None or ep_attr is None:
                continue
            if (ep_attr & 0x03) != 0x02:  # Bulk only
                continue
            if ep_addr & 0x80:
                ep_in = ep_addr
            else:
                ep_out = ep_addr
        if ep_in is not None and ep_out is not None:
            results.append((if_num, if_cls, ep_in, ep_out))
    return results


class UsbSession:
    def __init__(self, vid: int, pid: int, iface_filter: Optional[int] = None):
        self.vid = vid
        self.pid = pid
        self.ctx = ctypes.c_void_p()
        rc = libusb.libusb_init(ctypes.byref(self.ctx))
        if rc != LIBUSB_SUCCESS:
            raise RuntimeError(f"libusb_init failed: {err_str(rc)}")
        self.handle = libusb.libusb_open_device_with_vid_pid(self.ctx, vid, pid)
        if not self.handle:
            libusb.libusb_exit(self.ctx)
            raise FileNotFoundError(
                f"Cannot open USB device {vid:04x}:{pid:04x} (not found or permission denied)"
            )
        dev = libusb.libusb_get_device(self.handle)
        self.bus = libusb.libusb_get_bus_number(dev)
        self.addr = libusb.libusb_get_device_address(dev)
        self.interfaces = discover_bulk_interfaces(self.bus, self.addr)
        self.claimed_iface: Optional[int] = None

    def claim(self, if_num: int):
        if self.claimed_iface == if_num:
            return
        if self.claimed_iface is not None:
            self.release()
        if libusb.libusb_kernel_driver_active(self.handle, if_num) == 1:
            rc = libusb.libusb_detach_kernel_driver(self.handle, if_num)
            if rc != LIBUSB_SUCCESS:
                raise RuntimeError(f"detach kernel driver on if {if_num} failed: {err_str(rc)}")
        rc = libusb.libusb_claim_interface(self.handle, if_num)
        if rc != LIBUSB_SUCCESS:
            raise RuntimeError(f"claim_interface({if_num}) failed: {err_str(rc)}")
        self.claimed_iface = if_num

    def release(self):
        if self.claimed_iface is not None:
            libusb.libusb_release_interface(self.handle, self.claimed_iface)
            self.claimed_iface = None

    def write(self, ep_out: int, data: bytes, timeout_ms: int = 2000) -> int:
        transferred = ctypes.c_int(0)
        buf = ctypes.create_string_buffer(data, len(data))
        rc = libusb.libusb_bulk_transfer(
            self.handle, ep_out, buf, len(data), ctypes.byref(transferred), timeout_ms
        )
        if rc != LIBUSB_SUCCESS:
            raise IOError(f"bulk write ep=0x{ep_out:02x} failed: {err_str(rc)}")
        return transferred.value

    def read(self, ep_in: int, max_len: int = 0x10000, timeout_ms: int = 2000) -> bytes:
        transferred = ctypes.c_int(0)
        buf = ctypes.create_string_buffer(max_len)
        rc = libusb.libusb_bulk_transfer(
            self.handle, ep_in, buf, max_len, ctypes.byref(transferred), timeout_ms
        )
        if rc != LIBUSB_SUCCESS:
            raise IOError(f"bulk read ep=0x{ep_in:02x} failed: {err_str(rc)}")
        return buf.raw[: transferred.value]

    def close(self):
        try:
            self.release()
        finally:
            if self.handle:
                libusb.libusb_close(self.handle)
                self.handle = None
            if self.ctx:
                libusb.libusb_exit(self.ctx)
                self.ctx = None


# --- Normal Mode (0421:0661) NCSd JSON-RPC 2.0 Read-Only Probe ---

def ncsd_call(
    sess: UsbSession,
    ep_out: int,
    ep_in: int,
    msg_id: int,
    method: str,
    params: Optional[Dict] = None,
    timeout_ms: int = 1500,
) -> Dict:
    p = dict(params or {})
    p["MessageVersion"] = 0
    payload = json.dumps(
        {"jsonrpc": "2.0", "id": msg_id, "method": method, "params": p},
        separators=(",", ":"),
    ).encode("ascii")
    sess.write(ep_out, payload, timeout_ms=timeout_ms)
    raw = sess.read(ep_in, max_len=0x10000, timeout_ms=timeout_ms)
    text = raw.decode("ascii", errors="replace").strip("\x00\r\n ")
    return json.loads(text)


def probe_normal(show_imei: bool = False) -> int:
    sess = UsbSession(0x0421, 0x0661)
    try:
        print(f"Opened Normal Mode device 0421:0661 at Bus {sess.bus:03d} Dev {sess.addr:03d}")
        vendor_ifaces = [x for x in sess.interfaces if x[1] == 0xFF]
        print(f"Vendor bulk interfaces: {[(i, hex(ei), hex(eo)) for i, _, ei, eo in vendor_ifaces]}")

        # Try higher interface numbers first (WP8.1 NewCombiInterface is typically the higher MI)
        working = None
        msg_id = 0
        for if_num, _, ep_in, ep_out in reversed(vendor_ifaces):
            try:
                sess.claim(if_num)
                resp = ncsd_call(sess, ep_out, ep_in, msg_id, "ReadProductCode", timeout_ms=1000)
                msg_id += 1
                if "result" in resp or "error" in resp:
                    working = (if_num, ep_in, ep_out, resp)
                    print(f"NCSd JSON-RPC responded on Interface {if_num} (IN=0x{ep_in:02x}, OUT=0x{ep_out:02x})")
                    break
            except Exception as e:
                print(f"  Interface {if_num} did not answer NCSd: {e}")
                sess.release()

        if not working:
            print("ERROR: No vendor interface answered NCSd JSON-RPC.")
            return 1

        if_num, ep_in, ep_out, first_resp = working
        print("\n=== Nokia Lumia Normal Mode Read-Only Inventory ===")
        results: Dict[str, object] = {"ReadProductCode": first_resp.get("result", first_resp)}

        queries = [
            ("ReadManufacturerModelName", None),
            ("ReadOperatorName", None),
            ("ReadSwVersion", None),
            ("ReadHwVersion", None),
            ("ReadSystemAsicVersion", None),
            ("ReadModuleCode", None),
            ("ReadPublicId", None),
            ("ReadProductionDoneState", None),
            ("GetSecurityMode", None),
            ("ReadSimlockActive", None),
            ("GetUefiCertificateStatus", None),
            ("ReadBatteryLevel", None),
        ]
        if show_imei:
            queries.append(("ReadSerialNumber", {"SubscriptionId": 0}))

        for method, params in queries:
            try:
                resp = ncsd_call(sess, ep_out, ep_in, msg_id, method, params=params, timeout_ms=1500)
                msg_id += 1
                results[method] = resp.get("result", resp)
            except Exception as e:
                results[method] = f"<error: {e}>"

        for k, v in results.items():
            if isinstance(v, dict):
                formatted = {}
                for fk, fv in v.items():
                    if isinstance(fv, list) and all(isinstance(x, int) and 0 <= x <= 255 for x in fv):
                        formatted[fk] = bytes(fv).hex()
                    else:
                        formatted[fk] = fv
                print(f"  {k}: {json.dumps(formatted, ensure_ascii=False)}")
            else:
                print(f"  {k}: {v}")
        return 0
    finally:
        sess.close()


# --- UEFI Mode (0421:066e / 0421:0714) Read-Only Probe ---

APP_NAMES = {1: "BootManager", 2: "FlashApp", 3: "PhoneInfoApp"}


def decode_nokv(resp: bytes) -> Tuple[int, Dict]:
    info: Dict[str, object] = {"raw_hex": resp.hex()}
    if len(resp) < 6 or resp[:4] != b"NOKV":
        raise ValueError(f"Unexpected NOKV response: {resp[:16]!r}")
    app = resp[5]
    info["app_type"] = app
    info["app_name"] = APP_NAMES.get(app, f"Unknown({app})")
    if len(resp) >= 10:
        info["protocol_version"] = f"{resp[6]}.{resp[7]}"
        info["app_version"] = f"{resp[8]}.{resp[9]}"
    if len(resp) >= 11:
        count = resp[10]
        off = 11
        subblocks = []
        for _ in range(count):
            if off + 3 > len(resp):
                break
            sid = resp[off]
            slen = struct.unpack(">H", resp[off + 1 : off + 3])[0]
            payload = resp[off + 3 : off + 3 + slen]
            off += 3 + slen
            sb: Dict[str, object] = {"id": f"0x{sid:02x}", "len": slen}
            if app == 1:
                if sid == 0x01 and len(payload) >= 4:
                    sb["transfer_size"] = struct.unpack(">I", payload[:4])[0]
                elif sid == 0x04 and len(payload) >= 4:
                    sb["flash_protocol"] = f"{payload[0]}.{payload[1]}"
                    sb["flash_app"] = f"{payload[2]}.{payload[3]}"
            elif app == 2:
                if sid == 0x01 and len(payload) >= 4:
                    sb["transfer_size"] = struct.unpack(">I", payload[:4])[0]
                elif sid == 0x02 and len(payload) >= 4:
                    sb["write_buffer_size"] = struct.unpack(">I", payload[:4])[0]
                elif sid == 0x03 and len(payload) >= 4:
                    sb["emmc_sectors"] = struct.unpack(">I", payload[:4])[0]
                elif sid == 0x05:
                    sb["platform_id"] = payload.decode("ascii", "replace").strip("\x00 ")
                elif sid == 0x0F and len(payload) >= 8:
                    sb["security"] = {
                        "version": payload[0],
                        "platform_secure_boot": payload[1] == 1,
                        "secure_ffu": payload[2] == 1,
                        "jtag_disabled": payload[3] == 1,
                        "rdc_present": payload[4] == 1,
                        "authenticated": payload[5] in (1, 2),
                        "uefi_secure_boot": payload[6] == 1,
                        "secondary_hw_key": payload[7] == 1,
                    }
                elif sid == 0x10 and len(payload) >= 3:
                    sb["secure_ffu_mask"] = f"0x{struct.unpack('>H', payload[1:3])[0]:04x}"
            subblocks.append(sb)
        info["subblocks"] = subblocks
    return app, info


def uefi_cmd(sess: UsbSession, ep_out: int, ep_in: int, cmd: bytes, timeout_ms: int = 2000) -> bytes:
    sess.write(ep_out, cmd, timeout_ms=timeout_ms)
    return sess.read(ep_in, max_len=0x10000, timeout_ms=timeout_ms)


def open_uefi_session(wait_secs: float = 0.0) -> Tuple[UsbSession, int, int, int]:
    deadline = time.monotonic() + wait_secs
    pids = (0x066E, 0x0714)
    last_err = None
    while True:
        for pid in pids:
            try:
                sess = UsbSession(0x0421, pid)
                if not sess.interfaces:
                    sess.close()
                    continue
                if_num, _, ep_in, ep_out = sess.interfaces[0]
                sess.claim(if_num)
                return sess, if_num, ep_in, ep_out
            except Exception as e:
                last_err = e
        if time.monotonic() >= deadline:
            raise RuntimeError(f"UEFI Lumia device (0421:066e/0714) not accessible: {last_err}")
        time.sleep(0.15)


def parse_gpt_entries(gpt_bytes: bytes) -> List[Dict]:
    idx = gpt_bytes.find(b"EFI PART")
    if idx < 0:
        return []
    hdr = gpt_bytes[idx : idx + 92]
    if len(hdr) < 92:
        return []
    part_lba = struct.unpack_from("<Q", hdr, 72)[0]
    num_entries = struct.unpack_from("<I", hdr, 80)[0]
    entry_size = struct.unpack_from("<I", hdr, 84)[0]
    # Header is at LBA 1; entries typically follow right after (offset idx + 512)
    entries_off = idx + 512
    parts = []
    for i in range(num_entries):
        off = entries_off + i * entry_size
        if off + entry_size > len(gpt_bytes):
            break
        ent = gpt_bytes[off : off + entry_size]
        if ent[:16] == b"\x00" * 16:
            continue
        first_lba, last_lba, attrs = struct.unpack_from("<QQQ", ent, 32)
        name = ent[56:128].decode("utf-16-le", errors="replace").rstrip("\x00")
        parts.append(
            {
                "name": name,
                "first_lba": first_lba,
                "last_lba": last_lba,
                "size_kb": ((last_lba - first_lba + 1) * 512) // 1024,
            }
        )
    return parts


def probe_uefi(wait_secs: float = 0.0, allow_app_switch: bool = False) -> int:
    sess, if_num, ep_in, ep_out = open_uefi_session(wait_secs=wait_secs)
    try:
        print(f"Opened UEFI device {sess.vid:04x}:{sess.pid:04x} (if={if_num}, IN=0x{ep_in:02x}, OUT=0x{ep_out:02x})")
        # Disable reboot watchdog first (first transaction sometimes times out, retry once)
        for attempt in range(2):
            try:
                r = uefi_cmd(sess, ep_out, ep_in, b"NOKD", timeout_ms=2000)
                print(f"NOKD stay-awake: {r!r}")
                break
            except Exception as e:
                if attempt == 1:
                    print(f"Warning: NOKD failed: {e}")

        resp = uefi_cmd(sess, ep_out, ep_in, b"NOKV")
        app, info = decode_nokv(resp)
        print("\n=== NOKV Identify ===")
        print(json.dumps(info, indent=2, ensure_ascii=False))

        if app == 1:  # BootManager: read GPT via NOKT
            try:
                gpt_raw = uefi_cmd(sess, ep_out, ep_in, b"NOKT")
                parts = parse_gpt_entries(gpt_raw)
                print(f"\n=== GPT Partitions ({len(parts)} found) ===")
                for p in parts:
                    print(f"  {p['name']:<16} LBA {p['first_lba']:>10} .. {p['last_lba']:>10}  ({p['size_kb']} KiB)")
            except Exception as e:
                print(f"NOKT GPT read failed: {e}")

        if app == 2:  # FlashApp: read parameters via NOKXFR
            print("\n=== FlashApp Parameters (NOKXFR) ===")
            for param in ("RRKH", "FAI", "SS", "FCS", "DPI", "FVER"):
                req = bytearray(0x0B)
                req[0:6] = b"NOKXFR"
                req[7 : 7 + len(param)] = param.encode("ascii")
                try:
                    r = uefi_cmd(sess, ep_out, ep_in, bytes(req))
                    if len(r) >= 0x11 and r[:6] == b"NOKXFR":
                        vlen = r[0x10]
                        val = r[0x11 : 0x11 + vlen]
                        try:
                            ascii_val = val.decode("ascii").strip("\x00 ")
                            if ascii_val and all(32 <= ord(c) < 127 for c in ascii_val):
                                print(f"  {param}: {ascii_val} (hex={val.hex()})")
                            else:
                                print(f"  {param}: hex={val.hex()}")
                        except Exception:
                            print(f"  {param}: hex={val.hex()}")
                        if param == "SS" and len(val) >= 8:
                            print(
                                f"      -> is_test={val[0]}, platform_sb={val[1]!=0}, "
                                f"secure_ffu_efuse={val[2]!=0}, debug={val[3]!=0}, "
                                f"rdc={val[4]!=0}, auth={val[5]!=0}, uefi_sb={val[6]!=0}, hw_key={val[7]!=0}"
                            )
                    else:
                        print(f"  {param}: unexpected {r[:24]!r}")
                except Exception as e:
                    print(f"  {param}: error {e}")

        if app == 3:  # PhoneInfoApp: read TYPE, CTR via NOKXPH
            print("\n=== PhoneInfoApp Variables (NOKXPH) ===")
            for var in ("TYPE", "CTR"):
                req = bytearray(16)
                req[0:6] = b"NOKXPH"
                req[6 : 6 + len(var)] = var.encode("ascii")
                try:
                    r = uefi_cmd(sess, ep_out, ep_in, bytes(req))
                    if len(r) >= 8 and r[:6] == b"NOKXPH":
                        vlen = struct.unpack(">H", r[6:8])[0]
                        val = r[8 : 8 + vlen].decode("ascii", "replace").strip("\x00 ")
                        print(f"  {var}: {val}")
                    else:
                        print(f"  {var}: unexpected {r[:24]!r}")
                except Exception as e:
                    print(f"  {var}: error {e}")

        return 0
    finally:
        sess.close()


def main() -> int:
    ap = argparse.ArgumentParser(description="Read-only Lumia USB probe tool")
    ap.add_argument("mode", choices=["normal", "uefi"], help="Which USB mode to probe")
    ap.add_argument("--wait", type=float, default=0.0, help="Seconds to wait for UEFI device")
    ap.add_argument("--show-imei", action="store_true", help="Include IMEI in Normal mode query")
    args = ap.parse_args()

    if args.mode == "normal":
        return probe_normal(show_imei=args.show_imei)
    return probe_uefi(wait_secs=args.wait)


if __name__ == "__main__":
    sys.exit(main())
