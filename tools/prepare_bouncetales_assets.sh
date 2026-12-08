#!/usr/bin/env bash
# Prepare self-contained Bounce Tales HD asset pack from a user-supplied Nokia S40 BounceTales.jar (v2.0.3 / v2.0.25).
# Produces: <out_dir>/{raw,hd_png,audio} ready to deploy to /srv/media/games/bouncetales on Lumia 1020.
# Usage: ./tools/prepare_bouncetales_assets.sh <path/to/BounceTales.jar> [out_dir]
set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <path/to/BounceTales.jar> [out_dir]" >&2
    exit 1
fi

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
JAR_PATH="$1"
OUT_DIR="${2:-$REPO_ROOT/build-linux/bouncetales/hd-pack}"
WORK_RAW="$REPO_ROOT/build-linux/bouncetales/raw"
UPSCALER="$REPO_ROOT/build-linux/bouncetales/xbrz4x_bouncetales"

mkdir -p "$WORK_RAW" "$OUT_DIR/raw" "$OUT_DIR/hd_png" "$OUT_DIR/audio"

echo "=== [1/4] Extracting Bounce Tales JAR resources ==="
unzip -oq "$JAR_PATH" -d "$WORK_RAW"
find "$WORK_RAW" -maxdepth 1 -type f ! -name '*.class' ! -name '*.mid' -exec cp -f {} "$OUT_DIR/raw/" \;

echo "=== [2/4] Building & running per-subsprite isolated 4x xBRZ HD upscaler ==="
g++ -O3 -std=c++17 "$REPO_ROOT/tools/xbrz4x_bouncetales.cpp" \
    $(pkg-config --cflags --libs Qt6Gui) -o "$UPSCALER"
"$UPSCALER" "$WORK_RAW" "$OUT_DIR/hd_png"

echo "=== [3/4] Rendering original 8 MIDI tracks to 48 kHz Stereo WAV ==="
SF2=""
for cand in /usr/share/soundfonts/TimGM6mb.sf2 /usr/share/sounds/sf2/TimGM6mb.sf2 /usr/share/soundfonts/FluidR3_GM.sf2 /usr/share/soundfonts/default.sf2; do
    if [ -f "$cand" ]; then SF2="$cand"; break; fi
done
if [ -n "$SF2" ] && command -v fluidsynth >/dev/null 2>&1; then
    for m in aw ax ay az ba bb bc bd; do
        if [ -f "$WORK_RAW/${m}.mid" ]; then
            fluidsynth -ni -q -g 0.85 -r 48000 -F "$OUT_DIR/audio/${m}.wav" "$SF2" "$WORK_RAW/${m}.mid"
        fi
    done
else
    echo "Warning: fluidsynth or GM SoundFont not found; skipping MIDI->WAV render." >&2
fi

echo "=== [4/4] Done! Pack ready at: $OUT_DIR ==="
du -sh "$OUT_DIR"/*
