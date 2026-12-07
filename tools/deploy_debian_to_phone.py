#!/usr/bin/env python3
"""
High-speed USB CDC-ECM deployment of Debian 13 (Trixie) armhf rootfs onto
Nokia Lumia 1020 (/dev/mmcblk0p32 -> /debian-new), followed by native ARMv7
debootstrap --second-stage + offline apt install + hardware file preservation.
Does NOT switch root automatically until every verification check passes!
"""
import os
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import lumia_shell

TAR_PATH = "build-linux/debian-armhf/debian-trixie-armhf.tar"
HOST = "172.16.42.1"
STREAM_PORT = 2324


def stream_tar(tar_path: str):
    total = os.path.getsize(tar_path)
    print(f"=== [1/4] Preparing /debian-new and streaming {tar_path} ({total / 1048576:.1f} MiB) over USB ECM ===")
    lumia_shell.run(
        "rm -rf /debian-new /tmp/tar_rx.log /tmp/tar_rx.done && mkdir -p /debian-new && "
        "setsid sh -c '/bin/busybox nc -l -s 172.16.42.1 -p 2324 | "
        "/bin/busybox tar -C /debian-new -xf - >/tmp/tar_rx.log 2>&1; echo $? > /tmp/tar_rx.done' "
        "</dev/null >/dev/null 2>&1 &",
        timeout=15.0,
    )
    time.sleep(0.8)

    s = None
    for _ in range(15):
        try:
            s = socket.create_connection((HOST, STREAM_PORT), timeout=10.0)
            break
        except OSError:
            time.sleep(0.25)
    if s is None:
        raise RuntimeError("Could not connect to phone tar receiver on port 2324")

    t0 = time.time()
    sent = 0
    with open(tar_path, "rb") as f:
        while True:
            chunk = f.read(262144)
            if not chunk:
                break
            s.sendall(chunk)
            sent += len(chunk)
            if sent % (32 * 1048576) < 262144 or sent == total:
                dt = max(0.01, time.time() - t0)
                print(f"  sent {sent / 1048576:6.1f} / {total / 1048576:.1f} MiB ({sent / 1048576 / dt:.1f} MiB/s)", flush=True)
    s.shutdown(socket.SHUT_WR)
    s.close()

    # Wait for phone tar extraction to finish flushing
    for _ in range(60):
        out = lumia_shell.run("cat /tmp/tar_rx.done 2>/dev/null || echo WAIT", timeout=10.0).strip()
        if out != "WAIT":
            log = lumia_shell.run("cat /tmp/tar_rx.log 2>/dev/null || true", timeout=10.0).strip()
            print(f"Phone tar extract rc={out} log={log!r}")
            if out != "0":
                raise RuntimeError(f"Phone tar extraction failed: rc={out}")
            return
        time.sleep(0.5)
    raise RuntimeError("Timed out waiting for phone tar extraction")


def copy_phone_hardware_assets():
    print("\n=== [2/4] Copying phone hardware modules, firmware, splash, BT & RetroArch assets into /debian-new ===")
    import base64
    init_b64 = base64.b64encode(open("linux-port/initramfs/init", "rb").read()).decode("ascii")
    cmd = f"""
set -eu
# Debian Trixie uses usrmerge (/lib -> usr/lib). Copy into /debian-new/usr/lib if symlinked!
LIB_DST=/debian-new/lib
[ -L /debian-new/lib ] && LIB_DST=/debian-new/usr/lib
mkdir -p "$LIB_DST" /debian-new/usr/share /debian-new/var/lib /debian-new/root /debian-new/usr/local/bin

# Preserve static ARMv7 busybox as /usr/local/bin/lumia-busybox so apt busybox never breaks /init nc -e / udhcpd!
cp -a /debian-new/usr/bin/busybox /debian-new/usr/local/bin/lumia-busybox
chmod 0755 /debian-new/usr/local/bin/lumia-busybox
printf '%s' '{init_b64}' | base64 -d > /debian-new/init
chmod 0755 /debian-new/init

cp -a /lib/modules "$LIB_DST/"
cp -a /lib/firmware "$LIB_DST/"
[ -d /usr/share/lumia ] && cp -a /usr/share/lumia /debian-new/usr/share/
[ -f /usr/local/bin/lumia-nokia-boot ] && cp -a /usr/local/bin/lumia-nokia-boot /debian-new/usr/local/bin/
[ -d /var/lib/bluetooth ] && cp -a /var/lib/bluetooth /debian-new/var/lib/
[ -d /root/.config ] && cp -a /root/.config /debian-new/root/
[ -f /etc/wpa_supplicant.conf ] && cp -a /etc/wpa_supplicant.conf /debian-new/etc/

# Verify boot.img switch_root essentials inside /debian-new
ls -la /debian-new/init /debian-new/usr/local/bin/lumia-busybox /debian-new/etc/alpine-release "$LIB_DST/modules/msm.ko" "$LIB_DST/modules/lumia/lumia-maximus.ko"
ls -la /debian-new/usr/bin/busybox /debian-new/bin/busybox 2>/dev/null || true
"""
    print(lumia_shell.run(cmd, timeout=60.0))


def run_native_second_stage():
    print("\n=== [3/4] Running native ARMv7 debootstrap --second-stage + offline apt install in chroot ===")
    # Launch detached and tail log until completion so TCP socket never times out
    lumia_shell.run("""
rm -f /tmp/deb_setup.log /tmp/deb_setup.rc
setsid sh -c '
    mkdir -p /debian-new/dev /debian-new/proc /debian-new/sys /debian-new/run /debian-new/tmp
    mountpoint -q /debian-new/dev  || mount --bind /dev  /debian-new/dev
    mountpoint -q /debian-new/proc || mount -t proc proc /debian-new/proc
    mountpoint -q /debian-new/sys  || mount -t sysfs sys /debian-new/sys
    chroot /debian-new /root/finish-debian-chroot.sh > /tmp/deb_setup.log 2>&1
    rc=$?
    umount /debian-new/sys  2>/dev/null || true
    umount /debian-new/proc 2>/dev/null || true
    umount /debian-new/dev  2>/dev/null || true
    echo $rc > /tmp/deb_setup.rc
' </dev/null >/dev/null 2>&1 &
""", timeout=15.0)

    seen = 0
    for i in range(180):  # up to 6 minutes
        time.sleep(2.0)
        chunk = lumia_shell.run(f"tail -c +{seen + 1} /tmp/deb_setup.log 2>/dev/null || true", timeout=15.0)
        if chunk:
            sys.stdout.write(chunk)
            sys.stdout.flush()
            seen += len(chunk.encode("utf-8", errors="ignore"))
        rc = lumia_shell.run("cat /tmp/deb_setup.rc 2>/dev/null || echo RUNNING", timeout=10.0).strip()
        if rc != "RUNNING":
            print(f"\n=== chroot setup finished with rc={rc} ===", flush=True)
            if rc != "0":
                raise RuntimeError(f"Debian second-stage failed with rc={rc}")
            return
    raise RuntimeError("Timed out waiting for Debian chroot setup")


if __name__ == "__main__":
    if not os.path.isfile(TAR_PATH):
        print(f"ERROR: {TAR_PATH} not found", file=sys.stderr)
        sys.exit(1)
    stream_tar(TAR_PATH)
    copy_phone_hardware_assets()
    run_native_second_stage()
    print("\n=== ALL STAGE-2 VERIFICATIONS PASSED! READY FOR ATOMIC ROOT CUTOVER! ===")
