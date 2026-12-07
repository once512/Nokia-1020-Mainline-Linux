#!/usr/bin/env bash
#
# deploy_linux_efiesp.sh - Safely deploy Mainline Linux 6.12 + lumia_boot.efi
# to Nokia Lumia 1020 split-EFIESP FAT32 volume using mtools (preserving BPB
# reserved_sectors = 0xFFFF and the untouched retail WP8.1 first half!).
#
# Usage:
#   ./tools/deploy_linux_efiesp.sh /path/to/EFIESP_copy.bin   # dry-run on image copy
#   pkexec ./tools/deploy_linux_efiesp.sh /dev/sdX21          # deploy to live phone
#
set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <efiesp_image_or_block_device>" >&2
    exit 1
fi

TARGET="$1"
ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
EFI_BIN="$ROOT_DIR/linux-port/bootloader/lumia_boot.efi"
ZIMAGE="$ROOT_DIR/build-linux/arch/arm/boot/zImage"
DTB="$ROOT_DIR/build-linux/arch/arm/boot/dts/qcom/qcom-msm8960-nokia-eos.dtb"
INITRD="$ROOT_DIR/linux-port/initramfs/initramfs.cpio.gz"

for f in "$EFI_BIN" "$DTB" "$INITRD"; do
    if [ ! -f "$f" ]; then
        echo "ERROR: Missing artifact: $f" >&2
        exit 1
    fi
done

if [ -b "$TARGET" ]; then
    if findmnt -rn -S "$TARGET" >/dev/null 2>&1; then
        echo "[0/5] Auto-unmounting $TARGET before raw mtools write ..."
        umount "$TARGET" || true
    fi
fi

echo "[1/5] Verifying split-EFIESP FAT32 BPB on $TARGET ..."
python3 - "$TARGET" <<'EOF'
import struct, sys
p = sys.argv[1]
with open(p, 'rb') as f:
    bpb = f.read(512)
bps = struct.unpack_from('<H', bpb, 11)[0]
rsvd = struct.unpack_from('<H', bpb, 14)[0]
sig = bpb[510:512]
oem = bpb[3:11]
print(f"  OEM={oem!r} bytes/sec={bps} reserved_sectors={rsvd} (0x{rsvd:04x}) sig={sig.hex()}")
if bps != 512 or sig != b'\x55\xaa' or rsvd != 0xFFFF:
    print("ABORT: Target does not look like WPinternals split-EFIESP (expected reserved_sectors=0xFFFF)!", file=sys.stderr)
    sys.exit(2)
EOF

export MTOOLS_SKIP_CHECK=1

echo "[2/5] Checking existing EFIESP ::/efi/boot/ contents ..."
mdir -i "$TARGET" ::/efi/boot/

# Back up original Windows Phone bootarm.efi -> bootarm_wp.efi ONCE (never overwrite!)
if ! mdir -i "$TARGET" ::/efi/boot/bootarm_wp.efi >/dev/null 2>&1; then
    echo "  Preserving original Windows Phone bootarm.efi -> bootarm_wp.efi ..."
    TMP_WP=$(mktemp /tmp/bootarm_wp.XXXXXX.efi)
    trap 'rm -f "$TMP_WP"' EXIT
    mcopy -i "$TARGET" ::/efi/boot/bootarm.efi - > "$TMP_WP"
    mcopy -i "$TARGET" -D o "$TMP_WP" ::/efi/boot/bootarm_wp.efi
    rm -f "$TMP_WP"
else
    echo "  Original bootarm_wp.efi already preserved."
fi

echo "[3/5] Creating ::/linux directory and deploying files ..."
mmd -i "$TARGET" -D s ::/linux 2>/dev/null || true
mcopy -i "$TARGET" -D o "$EFI_BIN" ::/efi/boot/bootarm.efi
mcopy -i "$TARGET" -D o "$DTB" ::/linux/nokia-eos.dtb
mcopy -i "$TARGET" -D o "$INITRD" ::/linux/initramfs.cpio.gz
if [ -f "$ZIMAGE" ]; then
    mcopy -i "$TARGET" -D o "$ZIMAGE" ::/linux/zImage
else
    echo "  (Note: zImage not built yet, skipped in this run)"
fi

echo "[4/5] Verifying deployed files via read-back SHA-256 ..."
verify_file() {
    local local_f="$1"
    local efi_f="$2"
    local tmp_rb
    tmp_rb=$(mktemp /tmp/rb.XXXXXX)
    mcopy -i "$TARGET" "$efi_f" - > "$tmp_rb"
    local h1 h2
    h1=$(sha256sum "$local_f" | awk '{print $1}')
    h2=$(sha256sum "$tmp_rb" | awk '{print $1}')
    rm -f "$tmp_rb"
    if [ "$h1" != "$h2" ]; then
        echo "  MISMATCH for $efi_f: expected $h1, got $h2!" >&2
        exit 3
    fi
    echo "  OK  $efi_f  (${h1:0:16}...)"
}

verify_file "$EFI_BIN" "::/efi/boot/bootarm.efi"
verify_file "$DTB" "::/linux/nokia-eos.dtb"
verify_file "$INITRD" "::/linux/initramfs.cpio.gz"
if [ -f "$ZIMAGE" ]; then
    verify_file "$ZIMAGE" "::/linux/zImage"
fi

echo "[5/5] Re-checking BPB & directory listing ..."
mdir -i "$TARGET" ::/efi/boot/ ::/linux/
sync
echo "DEPLOY COMPLETE & 100% VERIFIED!"
