#!/usr/bin/env bash
# Build a complete, offline-installable Debian 13 (Trixie) armhf (glibc 2.41) rootfs tarball
# for Nokia Lumia 1020 on the fast x86_64 host using rootless podman.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK_DIR="$REPO_ROOT/build-linux/debian-armhf"
mkdir -p "$WORK_DIR"

if [ "${1:-}" != "--skip-cross" ]; then
    echo "=== Step 1: Ensure all Lumia armhf (glibc) binaries are cross-compiled ==="
    "$REPO_ROOT/tools/cross_build_armhf.sh"
fi

echo "=== Step 2: Build Debian 13 Trixie armhf rootfs + pre-download all armhf .deb packages ==="
podman run --rm --security-opt label=disable --cap-add=SYS_ADMIN \
    -v "$REPO_ROOT:/src" \
    -w /src \
    localhost/lumia-debian-builder \
    bash -ceu '
ROOTFS=/tmp/debian-rootfs
rm -rf "$ROOTFS"
mkdir -p "$ROOTFS"

MIRROR="http://mirrors.tuna.tsinghua.edu.cn/debian"

echo "--- [A] debootstrap --arch=armhf --foreign trixie ---"
debootstrap --arch=armhf --foreign --variant=minbase \
    --include=apt,ca-certificates,debian-archive-keyring,iproute2,procps,psmisc,kmod,locales,bash,dialog,whiptail \
    trixie "$ROOTFS" "$MIRROR"

echo "--- [B] Configure Tsinghua Debian Trixie sources inside target rootfs ---"
rm -f "$ROOTFS/etc/apt/sources.list"
mkdir -p "$ROOTFS/etc/apt/sources.list.d"
cat > "$ROOTFS/etc/apt/sources.list.d/debian.sources" <<EOF
Types: deb
URIs: http://mirrors.tuna.tsinghua.edu.cn/debian
Suites: trixie trixie-updates trixie-backports
Components: main contrib non-free non-free-firmware
Signed-By: /usr/share/keyrings/debian-archive-keyring.gpg
EOF

echo "--- [C] Pre-download all Lumia 1020 armhf runtime .deb packages on fast host ---"
# Use isolated apt state on host to resolve & download exact armhf dependency closure
APT_ST=/tmp/apt-dl
rm -rf "$APT_ST"
mkdir -p "$APT_ST/lists/partial" "$APT_ST/archives/partial" "$APT_ST/etc/sources.list.d"
cp "$ROOTFS/etc/apt/sources.list.d/debian.sources" "$APT_ST/etc/sources.list.d/"
# Seed status with already-unpacked debootstrap packages? Better: use empty status so EVERY dep is cached!
touch "$APT_ST/status"

APT_OPTS=(
    -o "APT::Architecture=armhf"
    -o "APT::Architectures::=armhf"
    -o "Dir::Etc=$APT_ST/etc"
    -o "Dir::Etc::sourcelist=/dev/null"
    -o "Dir::Etc::sourceparts=$APT_ST/etc/sources.list.d"
    -o "Dir::State=$APT_ST"
    -o "Dir::State::lists=$APT_ST/lists"
    -o "Dir::State::status=$APT_ST/status"
    -o "Dir::Cache=$APT_ST"
    -o "Dir::Cache::archives=$ROOTFS/var/cache/apt/archives"
    -o "Acquire::Languages=none"
)

mkdir -p "$ROOTFS/var/cache/apt/archives/partial"
apt-get "${APT_OPTS[@]}" update

PKGS=(
    # Wayland + Adreno 225 (FD220) Mesa GLES2 + Input
    sway seatd foot grim wvkbd udev dbus-daemon
    libgl1-mesa-dri libegl-mesa0 libgles2 libgbm1 libwayland-client0
    # Qt6 runtime + Wayland QPA + OpenGL
    libqt6widgets6 libqt6opengl6 libqt6gui6 libqt6core6t64
    libqt6dbus6 qt6-wayland qt6-qpa-plugins
    # CJK + Latin crisp fonts
    fonts-noto-cjk fonts-dejavu-core
    # Audio + Bluetooth A2DP + Media
    alsa-utils bluez bluez-alsa-utils mpv socat
    # Wi-Fi + Networking + USB Rescue + Utilities
    wpasupplicant iw udhcpc dosfstools net-tools openssh-server
    curl python3 vim-tiny less file strace tzdata
    # RetroArch + Libretro cores + OpenJDK 21 ARM32 HotSpot JIT!
    retroarch retroarch-assets libretro-core-info
    libretro-mgba libretro-gambatte libretro-nestopia
    libretro-snes9x libretro-genesisplusgx
    openjdk-21-jre timgm6mb-soundfont
)

apt-get "${APT_OPTS[@]}" install --download-only --no-install-recommends -y "${PKGS[@]}"
# Pre-download official trixie-backports Mesa (>= 26.1.6) to fix Adreno 225 FD220 eglCreateContext crash in Mesa 25.0.7
apt-get "${APT_OPTS[@]}" install --download-only --no-install-recommends -y -t trixie-backports \
    libgl1-mesa-dri libegl-mesa0 libgbm1 libglx-mesa0 mesa-libgallium mesa-vulkan-drivers 2>/dev/null || true
# Copy package list indices so apt works offline immediately on phone!
mkdir -p "$ROOTFS/var/lib/apt/lists/partial"
cp -a "$APT_ST/lists/"* "$ROOTFS/var/lib/apt/lists/" 2>/dev/null || true

# Save exact package list for stage-2 offline install inside chroot on phone
printf "%s\n" "${PKGS[@]}" > "$ROOTFS/root/lumia-debian-pkgs.txt"

echo "--- [D] Overlay Lumia 1020 boot scripts, configs, and host-cross-compiled binaries ---"
# 1. Static ARMv7 busybox (required by boot.img switch_root & /init USB recovery shell)
mkdir -p "$ROOTFS/usr/bin" "$ROOTFS/usr/sbin" "$ROOTFS/usr/local/bin" \
         "$ROOTFS/etc/lumia/foot" "$ROOTFS/etc/lumia/mpv" \
         "$ROOTFS/usr/lib/libretro" "$ROOTFS/usr/share/libretro/info" \
         "$ROOTFS/usr/share/retroarch/overlays/lumia" "$ROOTFS/usr/share/retroarch/overlays/flat" \
         "$ROOTFS/usr/share/soundfonts" "$ROOTFS/root/.gervill" "$ROOTFS/.gervill" \
         "$ROOTFS/srv" "$ROOTFS/proc" "$ROOTFS/sys" "$ROOTFS/dev" "$ROOTFS/run" "$ROOTFS/tmp"

cp /src/linux-port/initramfs/src/bin/busybox.static "$ROOTFS/usr/bin/busybox"
chmod 0755 "$ROOTFS/usr/bin/busybox"
mkdir -p "$ROOTFS/usr/local/libexec/lumia"
cp /src/linux-port/initramfs/src/bin/busybox.static "$ROOTFS/usr/local/libexec/lumia/busybox"
chmod 0755 "$ROOTFS/usr/local/libexec/lumia/busybox"
# Ensure /bin/busybox works both pre- and post-usrmerge
if [ ! -L "$ROOTFS/bin" ] && [ ! -e "$ROOTFS/bin/busybox" ]; then
    mkdir -p "$ROOTFS/bin"
    cp /src/linux-port/initramfs/src/bin/busybox.static "$ROOTFS/bin/busybox"
    chmod 0755 "$ROOTFS/bin/busybox"
fi

# 2. /init, /sbin/lumia-boot-services, and boot.img switch_root compat marker
cp /src/linux-port/initramfs/init "$ROOTFS/init"
chmod 0755 "$ROOTFS/init"
cp /src/linux-port/initramfs/lumia-boot-services "$ROOTFS/usr/sbin/lumia-boot-services"
chmod 0755 "$ROOTFS/usr/sbin/lumia-boot-services"
if [ ! -L "$ROOTFS/sbin" ]; then
    mkdir -p "$ROOTFS/sbin"
    cp /src/linux-port/initramfs/lumia-boot-services "$ROOTFS/sbin/lumia-boot-services"
    chmod 0755 "$ROOTFS/sbin/lumia-boot-services"
fi
echo "debian-13-trixie-armhf-glibc (boot.img switch_root compat marker)" > "$ROOTFS/etc/alpine-release"

# 3. Hostname, hosts, ALSA dmix, Sway/Foot/mpv configs
echo "lumia1020-eos" > "$ROOTFS/etc/hostname"
cat > "$ROOTFS/etc/hosts" <<EOF
127.0.0.1 localhost lumia1020-eos
::1       localhost ip6-localhost ip6-loopback
EOF
cp /src/linux-port/initramfs/asound.conf "$ROOTFS/etc/asound.conf"
cp /src/linux-port/apps/lumia-shell/system/sway.conf "$ROOTFS/etc/lumia/sway.conf"
cp /src/linux-port/apps/lumia-shell/system/foot.ini "$ROOTFS/etc/lumia/foot/foot.ini"
cp /src/linux-port/apps/lumia-shell/system/mpv-input.conf "$ROOTFS/etc/lumia/mpv/input.conf"

# 4. All lumia-* helper scripts
for s in lumia-audio-route lumia-back-key lumia-bt-ctl lumia-bt-start \
         lumia-desktop-start lumia-game-play lumia-home-key lumia-osk-toggle \
         lumia-screen-toggle lumia-usb-mode lumia-video-play lumia-vol-step; do
    cp "/src/linux-port/apps/lumia-shell/system/$s" "$ROOTFS/usr/local/bin/$s"
    chmod 0755 "$ROOTFS/usr/local/bin/$s"
done

# 5. Host-cross-compiled armhf glibc native binaries!
for b in lumia-shell lumia-bounce lumia-hid-send lumia-nokia-splash; do
    cp "/src/build-linux/armhf-bin/$b" "$ROOTFS/usr/local/bin/$b"
    chmod 0755 "$ROOTFS/usr/local/bin/$b"
done

# 6. Host-cross-compiled FreeJ2ME-Plus / 2048 / Mr.Boom armhf glibc cores + overlays + fast SF2
for core in freej2me_plus_libretro.so 2048_libretro.so mrboom_libretro.so; do
    if [ -f "/src/build-linux/armhf-bin/$core" ]; then
        cp "/src/build-linux/armhf-bin/$core" "$ROOTFS/usr/lib/libretro/"
    fi
done
if [ -f /src/build-linux/lumia-games/freej2me-src/src/libretro/freej2me_plus_libretro.info ]; then
    cp /src/build-linux/lumia-games/freej2me-src/src/libretro/freej2me_plus_libretro.info "$ROOTFS/usr/share/libretro/info/"
fi
if [ -d /src/build-linux/lumia-games/lumia-overlays ]; then
    cp -a /src/build-linux/lumia-games/lumia-overlays/* "$ROOTFS/usr/share/retroarch/overlays/lumia/"
fi
if [ -d /src/build-linux/lumia-games/common-overlays/gamepads/flat ]; then
    cp -a /src/build-linux/lumia-games/common-overlays/gamepads/flat/* "$ROOTFS/usr/share/retroarch/overlays/flat/"
fi
if [ -f /src/build-linux/lumia-games/Nokia_Retro_Fast.sf2 ]; then
    cp /src/build-linux/lumia-games/Nokia_Retro_Fast.sf2 "$ROOTFS/usr/share/soundfonts/"
    ln -sf /usr/share/soundfonts/Nokia_Retro_Fast.sf2 "$ROOTFS/root/.gervill/soundbank-emg.sf2"
    ln -sf /usr/share/soundfonts/Nokia_Retro_Fast.sf2 "$ROOTFS/.gervill/soundbank-emg.sf2"
fi

# 7. First-stage chroot finish script (runs natively on ARMv7 Lumia 1020!)
cat > "$ROOTFS/root/finish-debian-chroot.sh" <<'\''FINISH'\''
#!/bin/sh
set -eu
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export DEBIAN_FRONTEND=noninteractive
export LANG=C.UTF-8

echo "=== [1/4] Running debootstrap --second-stage natively on ARMv7 ==="
if [ -x /debootstrap/debootstrap ]; then
    /debootstrap/debootstrap --second-stage
fi

echo "=== [2/4] Configuring locales & root account ==="
echo "en_US.UTF-8 UTF-8" > /etc/locale.gen
locale-gen en_US.UTF-8 2>/dev/null || true
# Allow passwordless local root console & SSH key login
passwd -d root 2>/dev/null || true

echo "=== [3/4] Installing all pre-cached Debian 13 Trixie armhf packages (offline!) ==="
PKGS=$(tr "\n" " " < /root/lumia-debian-pkgs.txt)
apt-get install -y --no-download --no-install-recommends $PKGS
apt-get install -y --no-download --no-install-recommends -t trixie-backports \
    libgl1-mesa-dri libegl-mesa0 libgbm1 libglx-mesa0 mesa-libgallium 2>/dev/null || true
apt-get clean

echo "=== [4/4] Post-install Lumia integrations & verification ==="
# Ensure /bin/busybox static stays intact (in case package touched it)
chmod 0755 /usr/bin/busybox /init /usr/sbin/lumia-boot-services 2>/dev/null || true
# Ensure multiarch libretro cores are also visible in /usr/lib/libretro
mkdir -p /usr/lib/libretro
if [ -d /usr/lib/arm-linux-gnueabihf/libretro ]; then
    for so in /usr/lib/arm-linux-gnueabihf/libretro/*.so; do
        [ -f "$so" ] && ln -sf "$so" "/usr/lib/libretro/$(basename "$so")"
    done
fi
# Ensure FreeJ2ME-Plus uses true-color + single synth + system soundfont (HotSpot JIT is super fast!)
mkdir -p /root/.config/retroarch/config/FreeJ2ME-Plus
if [ ! -f /root/.config/retroarch/config/FreeJ2ME-Plus/FreeJ2ME-Plus.opt ]; then
    cat > /root/.config/retroarch/config/FreeJ2ME-Plus/FreeJ2ME-Plus.opt <<EOF
freej2me_resolution = "240x320"
freej2me_fps = "60"
freej2me_sound = "on"
freej2me_midifont = "off"
freej2me_numsynths = "1"
freej2me_phone = "Nokia"
freej2me_backlightcolor = "Disabled"
freej2me_analog_as_keypad = "off"
EOF
fi
# Ensure messagebus user & /run/dbus exist for D-Bus / BlueZ
mkdir -p /run/dbus /var/lib/bluetooth

echo "=== Native ARMv7 Verification ==="
cat /etc/os-release | head -n 4
ldd --version | head -n 1
java -version 2>&1
sway --version
retroarch --version | head -n 2
ldd /usr/local/bin/lumia-shell | grep -i "not found" && exit 1 || echo "lumia-shell ldd: ALL OK"
ldd /usr/local/bin/lumia-bounce | grep -i "not found" && exit 1 || echo "lumia-bounce ldd: ALL OK"
ldd /usr/lib/libretro/freej2me_plus_libretro.so | grep -i "not found" && exit 1 || echo "freej2me ldd: ALL OK"
echo "DEBIAN_CHROOT_READY=1"
FINISH
chmod 0755 "$ROOTFS/root/finish-debian-chroot.sh"

echo "--- [E] Packing rootfs tarball ---"
du -sh "$ROOTFS" "$ROOTFS/var/cache/apt/archives"
tar -C "$ROOTFS" --numeric-owner -cf /src/build-linux/debian-armhf/debian-trixie-armhf.tar .
ls -lh /src/build-linux/debian-armhf/debian-trixie-armhf.tar
'
