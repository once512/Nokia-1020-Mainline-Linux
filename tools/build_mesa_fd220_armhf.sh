#!/usr/bin/env bash
# Cross-compile Mesa 26.1.6 (freedreno + softpipe, zero LLVM, NEON -O3) for
# Nokia Lumia 1020 (RM-875 / Adreno 225 FD220 / Debian 13 Trixie armhf) with
# upstream commit 34b78fb2 ("freedreno/a2xx: fix the window scissor losing a
# row and a column") applied.
#
# Output staged under build-linux/mesa-build/stage/usr/local/mesa-lumia/
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
WORK_DIR="$ROOT_DIR/build-linux/mesa-build"
PATCH_FILE="$ROOT_DIR/linux-port/patches/mesa-26.1.6-fd2-window-scissor.patch"
PERF_PATCH_FILE="$ROOT_DIR/linux-port/patches/mesa-26.1.6-fd2-keep-perfcounters.patch"
MESA_VER="26.1.6"
TARBALL="$WORK_DIR/mesa_${MESA_VER}.orig.tar.xz"
SRC_DIR="$WORK_DIR/mesa-${MESA_VER}"

mkdir -p "$WORK_DIR"

if [ ! -f "$TARBALL" ]; then
    echo "==> Downloading mesa_${MESA_VER}.orig.tar.xz..."
    curl -fL -o "$TARBALL" \
        "http://mirrors.tuna.tsinghua.edu.cn/debian/pool/main/m/mesa/mesa_${MESA_VER}.orig.tar.xz"
fi

rm -rf "$SRC_DIR" "$WORK_DIR/build-armhf" "$WORK_DIR/stage"
tar -xf "$TARBALL" -C "$WORK_DIR"

echo "==> Applying upstream fd2 window-scissor fix (34b78fb2)..."
patch -d "$SRC_DIR" -p1 < "$PATCH_FILE"
echo "==> Keeping the a2xx RBBM busy counter enabled for GPU devfreq..."
patch -d "$SRC_DIR" -p1 < "$PERF_PATCH_FILE"

cat > "$WORK_DIR/Dockerfile.mesa" <<'EOF'
FROM localhost/lumia-debian-builder
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    meson ninja-build python3-mako python3-yaml python3-packaging \
    bison flex pkg-config patch \
    wayland-protocols libwayland-bin \
    libwayland-dev:armhf libwayland-egl-backend-dev:armhf \
    libdrm-dev:armhf libexpat1-dev:armhf zlib1g-dev:armhf \
    libzstd-dev:armhf libelf-dev:armhf libglvnd-dev:armhf \
    && rm -rf /var/lib/apt/lists/*
EOF

if ! podman image exists localhost/lumia-mesa-builder; then
    echo "==> Building localhost/lumia-mesa-builder container..."
    podman build -t localhost/lumia-mesa-builder -f "$WORK_DIR/Dockerfile.mesa" "$WORK_DIR"
fi

cat > "$WORK_DIR/armhf-cross.ini" <<'EOF'
[binaries]
c = 'arm-linux-gnueabihf-gcc'
cpp = 'arm-linux-gnueabihf-g++'
ar = 'arm-linux-gnueabihf-ar'
nm = 'arm-linux-gnueabihf-nm'
strip = 'arm-linux-gnueabihf-strip'
pkg-config = '/usr/bin/pkg-config'
wayland-scanner = '/usr/bin/wayland-scanner'

[built-in options]
c_args = ['-O3', '-march=armv7-a', '-mfpu=neon', '-mfloat-abi=hard']
cpp_args = ['-O3', '-march=armv7-a', '-mfpu=neon', '-mfloat-abi=hard']

[properties]
pkg_config_libdir = '/usr/lib/arm-linux-gnueabihf/pkgconfig:/usr/share/pkgconfig'

[host_machine]
system = 'linux'
cpu_family = 'arm'
cpu = 'armv7-a'
endian = 'little'
EOF

echo "==> Cross-compiling patched Mesa ${MESA_VER} for armhf..."
podman run --rm -v "$WORK_DIR:/work:Z" localhost/lumia-mesa-builder bash -c '
set -euo pipefail
ln -sf /usr/bin/arm-linux-gnueabihf-nm /usr/local/bin/nm
export PKG_CONFIG_LIBDIR=/usr/lib/arm-linux-gnueabihf/pkgconfig:/usr/share/pkgconfig
cd /work/mesa-'"$MESA_VER"'
meson setup /work/build-armhf \
    --cross-file /work/armhf-cross.ini \
    --prefix=/usr/local/mesa-lumia \
    --libdir=lib \
    -Dbuildtype=release \
    -Dplatforms=wayland \
    -Dgallium-drivers=freedreno,softpipe \
    -Dvulkan-drivers= \
    -Dllvm=disabled \
    -Degl=enabled \
    -Dgbm=enabled \
    -Dgles1=disabled \
    -Dgles2=enabled \
    -Dopengl=true \
    -Dglvnd=enabled \
    -Dglx=disabled \
    -Dvideo-codecs= \
    -Dgallium-va=disabled \
    -Dgallium-mediafoundation=disabled \
    -Dvalgrind=disabled \
    -Dlibunwind=disabled \
    -Dlmsensors=disabled \
    -Dstrip=true
ninja -C /work/build-armhf -j$(nproc)
DESTDIR=/work/stage ninja -C /work/build-armhf install
'

echo "==> Done! Staged libraries:"
ls -lh "$WORK_DIR/stage/usr/local/mesa-lumia/lib/"{libgallium-*.so,libEGL_mesa.so.0.0.0,libgbm.so.1.0.0} \
       "$WORK_DIR/stage/usr/local/mesa-lumia/lib/gbm/dri_gbm.so"
