#!/usr/bin/env bash
# Cross-compile all Nokia Lumia 1020 native armhf (glibc) binaries on the x86_64 host
# using the cached localhost/lumia-debian-builder container image (Debian 13 Trixie armhf).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT_DIR="$REPO_ROOT/build-linux/armhf-bin"
mkdir -p "$OUT_DIR"

podman run --rm --security-opt label=disable \
    -v "$REPO_ROOT:/src" \
    -w /src \
    localhost/lumia-debian-builder \
    bash -ceu '
OUT=/src/build-linux/armhf-bin
mkdir -p "$OUT"
CC=arm-linux-gnueabihf-gcc
CXX=arm-linux-gnueabihf-g++
MOC=/usr/lib/qt6/libexec/moc

echo "=== [1/6] Cross-compiling lumia-shell (Qt6 Widgets armhf glibc) ==="
QT_W_CFLAGS=$(pkg-config --cflags Qt6Widgets)
QT_W_LIBS=$(pkg-config --libs Qt6Widgets)
mkdir -p /tmp/build-shell /tmp/build-bounce /tmp/build-bt
cp /src/linux-port/apps/lumia-shell/main.cpp /tmp/build-shell/
$MOC /tmp/build-shell/main.cpp -o /tmp/build-shell/main.moc
$CXX -O2 -std=c++17 -fPIC $QT_W_CFLAGS -c /tmp/build-shell/main.cpp -o /tmp/build-shell/main.o
$CXX /tmp/build-shell/main.o -o "$OUT/lumia-shell" $QT_W_LIBS

echo "=== [2/6] Cross-compiling lumia-bounce (Qt6 OpenGL ES 2.0 armhf glibc) ==="
QT_GL_CFLAGS=$(pkg-config --cflags Qt6Gui Qt6OpenGL)
QT_GL_LIBS=$(pkg-config --libs Qt6Gui Qt6OpenGL)
cp /src/linux-port/apps/lumia-bounce/{main.cpp,audio.h,levels.h} /tmp/build-bounce/
$MOC /tmp/build-bounce/main.cpp -o /tmp/build-bounce/main.moc
$CXX -O2 -std=c++17 -fPIC $QT_GL_CFLAGS -c /tmp/build-bounce/main.cpp -o /tmp/build-bounce/main.o
$CXX /tmp/build-bounce/main.o -o "$OUT/lumia-bounce" $QT_GL_LIBS -ldl -lpthread

echo "=== [3/6] Cross-compiling lumia-bouncetales (Qt6 OpenGL ES 2.0 HD armhf glibc) ==="
cp /src/linux-port/apps/lumia-bouncetales/*.{h,cpp} /src/linux-port/apps/lumia-bouncetales/Makefile /tmp/build-bt/
make -C /tmp/build-bt -j"$(nproc)" CXX="$CXX" PKG_CFG=pkg-config TARGET="$OUT/lumia-bouncetales"

echo "=== [4/6] Cross-compiling lumia-hid-send (armhf glibc) ==="
$CC -O2 /src/linux-port/apps/lumia-shell/lumia_hid_send.c -o "$OUT/lumia-hid-send"

echo "=== [5/6] Cross-compiling lumia-nokia-splash (static freestanding armv7) ==="
$CC -O2 -marm -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -nostdlib -static -fno-pie -no-pie /src/linux-port/initramfs/src/lumia_nokia_splash.c -o "$OUT/lumia-nokia-splash"

if [ -d /src/build-linux/lumia-games/freej2me-src/src/libretro ]; then
    echo "=== [6/6] Cross-compiling freej2me_plus_libretro.so (armhf glibc) ==="
    rm -rf /tmp/build-j2me
    cp -a /src/build-linux/lumia-games/freej2me-src/src/libretro /tmp/build-j2me
    make -C /tmp/build-j2me -j"$(nproc)" CC="$CC" CXX="$CXX" AR=arm-linux-gnueabihf-ar clean all
    cp /tmp/build-j2me/freej2me_plus_libretro.so "$OUT/freej2me_plus_libretro.so"
fi

echo "=== Verification (file + ELF interpreter) ==="
file "$OUT"/*
ls -lh "$OUT"
'
