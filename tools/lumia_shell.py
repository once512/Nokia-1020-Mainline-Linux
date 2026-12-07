#!/usr/bin/env python3
"""
lumia_shell.py - Fast TCP root shell client for Mainline Linux on Nokia Lumia 1020
(172.16.42.1:2323 over USB CDC-ECM Ethernet).
"""

import socket
import sys
import time


def run(cmd: str, host: str = "172.16.42.1", port: int = 2323, timeout: float = 15.0) -> str:
    last_err = None
    s = None
    for _ in range(10):
        try:
            s = socket.create_connection((host, port), timeout=5.0)
            break
        except ConnectionRefusedError as e:
            last_err = e
            time.sleep(0.25)
    if s is None:
        raise last_err
    s.settimeout(timeout)
    payload = (cmd + "\nexit\n").encode("utf-8")
    s.sendall(payload)
    chunks = []
    while True:
        try:
            c = s.recv(65536)
            if not c:
                break
            chunks.append(c)
        except socket.timeout:
            break
    s.close()
    return b"".join(chunks).decode("utf-8", errors="replace")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print("Usage: lumia_shell.py '<command>'", file=sys.stderr)
        sys.exit(1)
    sys.stdout.write(run(" ".join(sys.argv[1:])))
