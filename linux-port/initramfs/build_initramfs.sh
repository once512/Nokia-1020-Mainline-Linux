#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$DIR/rootfs"
BB="$DIR/src/bin/busybox.static"

if [ ! -x "$BB" ]; then
    echo "ERROR: $BB not found or not executable" >&2
    exit 1
fi

rm -rf "$ROOT"
mkdir -p "$ROOT"/{bin,sbin,usr/bin,usr/sbin,proc,sys,dev,etc,run,tmp,mnt,root,lib/modules}

cp -a "$BB" "$ROOT/bin/busybox"
chmod 0755 "$ROOT/bin/busybox"
ln -sf busybox "$ROOT/bin/sh"

cp -a "$DIR/init" "$ROOT/init"
chmod 0755 "$ROOT/init"

# Include loadable DRM/panel kernel modules if built (strip debug info for tiny initramfs)
BUILD_DIR="$DIR/../../build-linux"
if [ -d "$BUILD_DIR/drivers/gpu/drm" ]; then
    find "$BUILD_DIR/drivers/gpu/drm" -name "*.ko" -exec sh -c '
        dst_dir="$1"; shift
        for ko do
            dst="$dst_dir/$(basename "$ko")"
            cp -a "$ko" "$dst"
            arm-none-eabi-strip --strip-unneeded "$dst"
            ls -lh "$dst"
        done
    ' sh "$ROOT/lib/modules" {} +
fi

cat > "$ROOT/etc/passwd" <<'EOF'
root::0:0:root:/root:/bin/sh
EOF
cat > "$ROOT/etc/group" <<'EOF'
root:x:0:
EOF
cat > "$ROOT/etc/hosts" <<'EOF'
127.0.0.1 localhost lumia1020-eos
EOF

(
    cd "$ROOT"
    find . -print0 | cpio --null -ov --format=newc 2>/dev/null | gzip -9 > "$DIR/initramfs.cpio.gz"
)

ls -lh "$DIR/initramfs.cpio.gz"
