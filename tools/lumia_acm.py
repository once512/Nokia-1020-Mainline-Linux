#!/usr/bin/env python3
"""
lumia_acm.py - Execute commands on Nokia Lumia 1020 Mainline Linux over /dev/ttyACM0.
"""

import fcntl
import os
import select
import struct
import sys
import termios
import time


def acm_exec(cmd: str, dev: str = "/dev/ttyACM0", timeout: float = 15.0) -> str:
    fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        # Raw mode, 115200 8N1, no local echo
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = (attrs[2] & ~(termios.CSIZE | termios.PARENB | termios.CSTOPB)) | termios.CS8 | termios.CLOCAL | termios.CREAD
        attrs[3] = 0
        attrs[4] = termios.B115200
        attrs[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        # Assert DTR + RTS so USB Gadget f_acm enables ttyGS0 I/O
        fcntl.ioctl(fd, 0x5416, struct.pack("I", 0x002 | 0x004))
        time.sleep(0.1)
        termios.tcflush(fd, termios.TCIOFLUSH)

        # Wake prompt and drain any stale output
        os.write(fd, b"\n")
        t_drain = time.monotonic()
        while time.monotonic() - t_drain < 0.4:
            r, _, _ = select.select([fd], [], [], 0.1)
            if r:
                try:
                    os.read(fd, 4096)
                except BlockingIOError:
                    pass
            else:
                break

        start_m = f"__S_{int(time.time()*1000)%100000}__"
        end_m = f"__E_{int(time.time()*1000)%100000}__"
        payload = f"echo {start_m}; {cmd}; echo {end_m}\n".encode("utf-8")
        # Write in chunks so USB ACM FIFO never drops
        for i in range(0, len(payload), 64):
            os.write(fd, payload[i:i + 64])
            time.sleep(0.01)

        buf = bytearray()
        t0 = time.monotonic()
        end_b = end_m.encode("ascii")
        start_b = start_m.encode("ascii")
        while time.monotonic() - t0 < timeout:
            r, _, _ = select.select([fd], [], [], 0.2)
            if r:
                try:
                    chunk = os.read(fd, 8192)
                    if chunk:
                        buf += chunk
                        # Look for end marker AFTER start marker (skipping echoed command)
                        s_idx = buf.find(b"\n" + start_b)
                        if s_idx >= 0 and buf.find(b"\n" + end_b, s_idx) >= 0:
                            break
                except BlockingIOError:
                    pass
    finally:
        os.close(fd)

    text = buf.decode("utf-8", errors="replace").replace("\r\n", "\n").replace("\r", "\n")
    s_pos = text.find("\n" + start_m + "\n")
    if s_pos < 0:
        s_pos = text.find(start_m + "\n")
        if s_pos >= 0:
            s_pos += len(start_m) + 1
    else:
        s_pos += len(start_m) + 2
    if s_pos < 0:
        return text
    e_pos = text.find("\n" + end_m, s_pos)
    if e_pos < 0:
        e_pos = text.find(end_m, s_pos)
    if e_pos < 0:
        return text[s_pos:]
    return text[s_pos:e_pos] + "\n"


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("Usage: lumia_acm.py '<command>'", file=sys.stderr)
        sys.exit(1)
    cmd = " ".join(sys.argv[1:])
    sys.stdout.write(acm_exec(cmd, timeout=25.0))
