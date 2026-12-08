#!/usr/bin/env python3
"""
Fast 1-command deploy tool for host-cross-compiled Debian 13 (armhf glibc)
binaries and Lumia system scripts to the USB-connected Nokia Lumia 1020.

Usage:
    ./tools/cross_build_armhf.sh
    python3 tools/deploy_armhf_bin.py                 # deploy all binaries + scripts
    python3 tools/deploy_armhf_bin.py lumia-bounce    # deploy only lumia-bounce
    python3 tools/deploy_armhf_bin.py lumia-shell --restart-shell
"""

import argparse
import base64
import os
import socket
import sys
import time

HOST = os.environ.get("LUMIA_IP", "172.16.42.1")
PORT = int(os.environ.get("LUMIA_PORT", "2323"))
DATA_PORT = 2325

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN_DIR = os.path.join(REPO_ROOT, "build-linux", "armhf-bin")
SYS_DIR = os.path.join(REPO_ROOT, "linux-port", "apps", "lumia-shell", "system")

TARGETS = {
    "lumia-shell": (os.path.join(BIN_DIR, "lumia-shell"), "/usr/local/bin/lumia-shell", "0755"),
    "lumia-bounce": (os.path.join(BIN_DIR, "lumia-bounce"), "/usr/local/bin/lumia-bounce", "0755"),
    "lumia-bouncetales": (os.path.join(BIN_DIR, "lumia-bouncetales"), "/usr/local/bin/lumia-bouncetales", "0755"),
    "lumia-hid-send": (os.path.join(BIN_DIR, "lumia-hid-send"), "/usr/local/bin/lumia-hid-send", "0755"),
    "lumia-nokia-splash": (os.path.join(BIN_DIR, "lumia-nokia-splash"), "/usr/local/bin/lumia-nokia-splash", "0755"),
    "freej2me": (os.path.join(BIN_DIR, "freej2me_plus_libretro.so"), "/usr/lib/libretro/freej2me_plus_libretro.so", "0755"),
    "2048": (os.path.join(BIN_DIR, "2048_libretro.so"), "/usr/lib/libretro/2048_libretro.so", "0755"),
    "mrboom": (os.path.join(BIN_DIR, "mrboom_libretro.so"), "/usr/lib/libretro/mrboom_libretro.so", "0755"),
}

SYSTEM_SCRIPTS = [
    "lumia-audio-route", "lumia-back-key", "lumia-bt-ctl", "lumia-bt-start",
    "lumia-desktop-start", "lumia-game-play", "lumia-home-key", "lumia-osk-toggle",
    "lumia-screen-toggle", "lumia-usb-mode", "lumia-video-play", "lumia-vol-step",
]


def connect_retry(port=PORT, retries=20):
    for _ in range(retries):
        try:
            return socket.create_connection((HOST, port), timeout=10)
        except OSError:
            time.sleep(0.25)
    raise RuntimeError(f"Cannot connect to {HOST}:{port}")


def phone_cmd(cmd, timeout=30.0):
    s = connect_retry(PORT)
    s.settimeout(timeout)
    s.sendall((cmd + "\nexit\n").encode())
    s.shutdown(socket.SHUT_WR)
    chunks = []
    while True:
        try:
            d = s.recv(65536)
            if not d:
                break
            chunks.append(d)
        except socket.timeout:
            break
    s.close()
    time.sleep(0.2)
    return b"".join(chunks).decode("utf-8", errors="replace")


def push_file(local_path, remote_path, mode="0755"):
    if not os.path.isfile(local_path):
        print(f"  [SKIP] missing {local_path}")
        return False
    data = open(local_path, "rb").read()
    t0 = time.time()
    if len(data) > 512 * 1024:
        s_ctl = connect_retry(PORT)
        s_ctl.sendall(
            f"/usr/local/libexec/lumia/busybox nc -l -p {DATA_PORT} > {remote_path}.tmp && "
            f"mv -f {remote_path}.tmp {remote_path} && chmod {mode} {remote_path} && echo STREAM_OK\nexit\n".encode()
        )
        s_ctl.shutdown(socket.SHUT_WR)
        time.sleep(0.5)
        s_data = connect_retry(DATA_PORT)
        s_data.sendall(data)
        s_data.shutdown(socket.SHUT_WR)
        s_data.close()
        out = b""
        s_ctl.settimeout(20)
        while True:
            try:
                d = s_ctl.recv(4096)
                if not d:
                    break
                out += d
            except socket.timeout:
                break
        s_ctl.close()
        time.sleep(0.2)
        if b"STREAM_OK" not in out:
            raise RuntimeError(f"Stream failed for {remote_path}: {out.decode(errors='replace')}")
    else:
        b64 = base64.b64encode(data).decode()
        out = phone_cmd(
            f"base64 -d <<'B64EOF' > {remote_path}.tmp\n{b64}\nB64EOF\n"
            f"mv -f {remote_path}.tmp {remote_path} && chmod {mode} {remote_path} && echo B64_OK"
        )
        if "B64_OK" not in out:
            raise RuntimeError(f"Upload failed for {remote_path}: {out}")
    dt = time.time() - t0
    print(f"  [OK] {os.path.basename(local_path)} -> {remote_path} ({len(data)/1024:.1f} KiB in {dt:.2f}s)")
    return True


def main():
    ap = argparse.ArgumentParser(description="Deploy cross-compiled armhf binaries to Lumia 1020")
    ap.add_argument("targets", nargs="*", help=f"Subset of {list(TARGETS.keys()) + ['scripts']} (default: all binaries)")
    ap.add_argument("--with-scripts", action="store_true", help="Also push lumia-* system scripts")
    ap.add_argument("--restart-shell", action="store_true", help="Gracefully restart lumia-shell (never kills sway)")
    args = ap.parse_args()

    selected = args.targets if args.targets else list(TARGETS.keys())
    for name in selected:
        if name == "scripts":
            args.with_scripts = True
            continue
        if name not in TARGETS:
            print(f"Unknown target '{name}'. Available: {', '.join(TARGETS.keys())}, scripts", file=sys.stderr)
            sys.exit(1)
        push_file(*TARGETS[name])

    if args.with_scripts:
        for sc in SYSTEM_SCRIPTS:
            push_file(os.path.join(SYS_DIR, sc), f"/usr/local/bin/{sc}", "0755")

    phone_cmd("sync")

    if args.restart_shell:
        print("Restarting lumia-shell gracefully (Sway untouched)...")
        out = phone_cmd(
            "killall lumia-shell 2>/dev/null || true; sleep 0.5; "
            "XDG_RUNTIME_DIR=/run/lumia-xdg WAYLAND_DISPLAY=wayland-1 "
            "QT_QPA_PLATFORM=wayland QT_WAYLAND_DISABLE_WINDOWDECORATION=1 "
            "nohup /usr/local/bin/lumia-shell >/run/lumia-shell.log 2>&1 </dev/null & "
            "sleep 1; pidof lumia-shell"
        )
        print("  lumia-shell PID:", out.strip())


if __name__ == "__main__":
    main()
