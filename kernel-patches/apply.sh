#!/usr/bin/env bash
# Apply the Nokia Lumia 1020 (RM-875 / eos) Mainline Linux 6.12 patch series.
#
# Usage:
#   ./kernel-patches/apply.sh /path/to/linux-6.12
#   ./kernel-patches/apply.sh --check /path/to/linux-6.12
#   ./kernel-patches/apply.sh --skip-compat /path/to/linux-6.12
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SERIES_FILE="$SCRIPT_DIR/series"

CHECK_ONLY=0
SKIP_COMPAT=0
TARGET=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --check)
            CHECK_ONLY=1
            shift
            ;;
        --skip-compat)
            SKIP_COMPAT=1
            shift
            ;;
        -h|--help)
            echo "Usage: $0 [--check] [--skip-compat] <linux-6.12-source-dir>"
            exit 0
            ;;
        *)
            TARGET="$1"
            shift
            ;;
    esac
done

if [[ -z "$TARGET" || ! -d "$TARGET" ]]; then
    echo "Error: please specify a valid Linux 6.12 source directory." >&2
    exit 1
fi

PATCH_LIST=()
while IFS= read -r line; do
    [[ -z "$line" || "$line" == \#* ]] && continue
    if [[ "$SKIP_COMPAT" -eq 1 && "$line" == *"mesa-lt-26-2-compat"* ]]; then
        echo "[SKIP] $line (--skip-compat)"
        continue
    fi
    PATCH_LIST+=("$SCRIPT_DIR/$line")
done < "$SERIES_FILE"

if [[ "$CHECK_ONLY" -eq 1 ]]; then
    echo "Checking ${#PATCH_LIST[@]} patches against $TARGET ..."
    git -C "$TARGET" apply --check --verbose "${PATCH_LIST[@]}" 2>&1 | tail -n 20
    echo "OK: all ${#PATCH_LIST[@]} patches apply cleanly!"
else
    for p in "${PATCH_LIST[@]}"; do
        echo "[APPLY] $(basename "$p")"
        git -C "$TARGET" apply "$p"
    done
    echo "Done: applied ${#PATCH_LIST[@]} patches cleanly to $TARGET."
fi
