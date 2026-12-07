#!/usr/bin/env python3
"""
Convert the high-definition 800x480 master Nokia "Big Hand Grasping Little Hand"
(N900 / Symbian era) startup video + authentic 5-note studio startup chime
(B4 - A4 - C#4 - E4 - A4) into native 768x1280 XRGB8888 (.ani) and 48 kHz
stereo (.wav) boot assets for Nokia Lumia 1020 (Mainline Linux 6.12).
"""

import array
import os
import struct
import subprocess
import tempfile
import wave

import cairo

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(REPO_ROOT, "build-linux/lumia-step2")
HD_DIR = os.path.join(OUT_DIR, "nokia-hd")
FRAMES_DIR = os.path.join(HD_DIR, "nh_24fps")
SRC_WAV = os.path.join(HD_DIR, "nokia-hands.wav")

OUT_WAV = os.path.join(OUT_DIR, "nokia-startup.wav")
OUT_ANI = os.path.join(OUT_DIR, "nokia-handshake.ani")

W, H = 768, 1280
FPS = 24
HOLD_SRC_FRAME = 92   # Last fully bright crisp clasped-hands + NOKIA frame before source fade
HOLD_END_FRAME = 126  # Stately nostalgic linger (~5.25s)
NUM_FRAMES = 141      # 5.88 seconds total (clean 0.6s fade-out to black)


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    if edge1 == edge0:
        return 1.0 if x >= edge1 else 0.0
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def prepare_authentic_wav() -> None:
    with wave.open(SRC_WAV, "rb") as wf:
        sr = wf.getframerate()
        ch = wf.getnchannels()
        sw = wf.getsampwidth()
        assert (sr, ch, sw) == (48000, 2, 2), (sr, ch, sw)
        raw = wf.readframes(wf.getnframes())

    samples = array.array("h")
    samples.frombytes(raw)
    nf = len(samples) // 2
    peak = max(abs(x) for x in samples) or 1
    # Clean studio normalize to ~23,000 (~-3 dBFS; rich, crisp, 100% CoolFlux safe)
    scale = 23000.0 / peak
    fade_in = int(sr * 0.02)
    fade_out = int(sr * 0.25)

    for i in range(nf):
        gain = scale
        if i < fade_in:
            gain *= i / fade_in
        elif i > nf - fade_out:
            gain *= (nf - i) / fade_out
        idx = i * 2
        samples[idx] = int(max(-32767, min(32767, round(samples[idx] * gain))))
        samples[idx + 1] = int(max(-32767, min(32767, round(samples[idx + 1] * gain))))

    with wave.open(OUT_WAV, "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(samples.tobytes())

    print(f"[audio] Wrote HD master {OUT_WAV} ({os.path.getsize(OUT_WAV):,} B, {nf/sr:.2f}s @ 48kHz stereo, orig_peak={peak})")


def build_fast_encoder():
    c_src = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static inline int pix_close(uint32_t a, uint32_t b) {
    if (a == b) return 1;
    int db = (int)(a & 0xff) - (int)(b & 0xff);
    if (db < -1 || db > 1) return 0;
    int dg = (int)((a >> 8) & 0xff) - (int)((b >> 8) & 0xff);
    if (dg < -1 || dg > 1) return 0;
    int dr = (int)((a >> 16) & 0xff) - (int)((b >> 16) & 0xff);
    if (dr < -1 || dr > 1) return 0;
    if ((a & 0xffffff) == 0 && (b & 0xffffff) != 0) return 0;
    return 1;
}

int main(int argc, char **argv) {
    if (argc != 5) return 1;
    uint32_t npix = (uint32_t)strtoul(argv[1], NULL, 10);
    FILE *fp = fopen(argv[2], "rb");
    FILE *fc = fopen(argv[3], "rb");
    if (!fp || !fc) return 2;
    uint32_t *prev = malloc(npix * 4);
    uint32_t *curr = malloc(npix * 4);
    uint32_t *out  = malloc((npix + 65536) * 4);
    if (!prev || !curr || !out) return 3;
    if (fread(prev, 4, npix, fp) != npix) return 4;
    if (fread(curr, 4, npix, fc) != npix) return 5;
    fclose(fp); fclose(fc);

    uint32_t o = 0, i = 0;
    while (i < npix) {
        uint32_t s = i;
        while (i < npix && pix_close(curr[i], prev[i])) i++;
        if (i > s) {
            out[o++] = (0u << 30) | (i - s);
            continue;
        }
        uint32_t col = curr[i];
        uint32_t r = i;
        while (r < npix && curr[r] == col && !pix_close(curr[r], prev[r])) r++;
        if (r - i >= 6) {
            out[o++] = (1u << 30) | (r - i);
            out[o++] = col;
            for (uint32_t k = i; k < r; k++) prev[k] = col;
            i = r;
            continue;
        }
        uint32_t start = i;
        while (i < npix) {
            if (pix_close(curr[i], prev[i])) {
                uint32_t u = i;
                while (u < npix && pix_close(curr[u], prev[u])) u++;
                if (u - i >= 4) break;
                i = u;
                continue;
            }
            uint32_t c2 = curr[i], u2 = i;
            while (u2 < npix && curr[u2] == c2 && !pix_close(curr[u2], prev[u2])) u2++;
            if (u2 - i >= 8) break;
            i = u2;
        }
        uint32_t cnt = i - start;
        out[o++] = (2u << 30) | cnt;
        for (uint32_t k = 0; k < cnt; k++) {
            out[o++] = curr[start + k];
            prev[start + k] = curr[start + k];
        }
    }

    FILE *fn = fopen(argv[4], "wb");
    if (fn) { fwrite(prev, 4, npix, fn); fclose(fn); }

    uint32_t payload_bytes = o * 4;
    fwrite(&payload_bytes, 4, 1, stdout);
    fwrite(out, 4, o, stdout);
    free(prev); free(curr); free(out);
    return 0;
}
"""
    td = tempfile.mkdtemp(prefix="noki-hd-enc-")
    c_path = os.path.join(td, "enc.c")
    bin_path = os.path.join(td, "enc")
    open(c_path, "w").write(c_src)
    subprocess.run(["gcc", "-O3", c_path, "-o", bin_path], check=True)
    return td, bin_path


def build_authentic_ani() -> None:
    enc_dir, enc_bin = build_fast_encoder()
    prev_raw = os.path.join(enc_dir, "prev.raw")
    curr_raw = os.path.join(enc_dir, "curr.raw")
    next_raw = os.path.join(enc_dir, "next.raw")
    open(prev_raw, "wb").write(b"\x00" * (W * H * 4))

    surf = cairo.ImageSurface(cairo.FORMAT_RGB24, W, H)
    ctx = cairo.Context(surf)

    # 800x480 native master: symmetric crop (90px off both left & right -> x=90..710)
    # keeps NOKIA wordmark dead-center at x=384 and both forearms exiting off the side bezels!
    crop_x0 = 90.0
    crop_w = 620.0
    src_h = 480.0
    scale = W / crop_w          # 1.2387
    dest_h = src_h * scale      # 594.6 px
    y_dest = (H - dest_h) * 0.5 # 342.7 px

    feather_h = 22.0

    previews = {
        18: os.path.join(OUT_DIR, "hd_preview_1_open.png"),
        35: os.path.join(OUT_DIR, "hd_preview_2_clasp.png"),
        68: os.path.join(OUT_DIR, "hd_preview_3_nokia.png"),
    }

    with open(OUT_ANI, "wb") as ani:
        ani.write(struct.pack("<4sIIIII", b"NOKI", W, H, FPS, NUM_FRAMES, 0))

        for f in range(NUM_FRAMES):
            # Map timeline:
            # 0..8: black intro -> smooth fade to pure white
            # 9..HOLD_SRC_FRAME: exact 24fps HD handshake frames synced 1:1 to audio
            # HOLD_SRC_FRAME+1..HOLD_END_FRAME: crisp stately hold on clasped hands + NOKIA
            # HOLD_END_FRAME+1..NUM_FRAMES-1: silky uniform full-screen fade-out to black
            src_idx = min(f, HOLD_SRC_FRAME)
            if f < 9:
                # Smooth quick wake-up from black -> pure white matching source flash at f=9
                alpha = smoothstep(2.0, 9.0, float(f))
                src_surf = None
            else:
                fade_out = 1.0 - smoothstep(float(HOLD_END_FRAME), float(NUM_FRAMES - 1), float(f))
                alpha = fade_out
                src_surf = cairo.ImageSurface.create_from_png(
                    os.path.join(FRAMES_DIR, f"f_{src_idx:04d}.png")
                )

            # Base pure OLED black
            ctx.set_operator(cairo.OPERATOR_SOURCE)
            ctx.set_source_rgb(0.0, 0.0, 0.0)
            ctx.paint()

            if alpha > 0.002:
                ctx.set_operator(cairo.OPERATOR_OVER)
                # Full-screen pure Nokia white canvas
                ctx.set_source_rgb(1.0, 1.0, 1.0)
                ctx.paint()

                if src_surf is not None:
                    # Composite 800x480 master cropped to x=110..746 so arms exit cleanly off bezels
                    ctx.save()
                    ctx.rectangle(0, y_dest, W, dest_h)
                    ctx.clip()
                    ctx.translate(-crop_x0 * scale, y_dest)
                    ctx.scale(scale, scale)
                    pat = cairo.SurfacePattern(src_surf)
                    pat.set_filter(cairo.FILTER_BEST)
                    ctx.set_source(pat)
                    ctx.paint()
                    ctx.restore()

                    # Seamless top-edge soft white feather over the top 26px of the 461px band
                    # (blends forearm corner exits invisibly into the bright studio white!)
                    ctx.save()
                    fg = cairo.LinearGradient(0, y_dest, 0, y_dest + feather_h)
                    fg.add_color_stop_rgba(0.0, 1.0, 1.0, 1.0, 1.0)
                    fg.add_color_stop_rgba(1.0, 1.0, 1.0, 1.0, 0.0)
                    ctx.set_source(fg)
                    ctx.rectangle(0, y_dest, W, feather_h)
                    ctx.fill()
                    ctx.restore()

                # Uniform fade-in / fade-out against OLED black
                if alpha < 0.999:
                    ctx.save()
                    ctx.set_source_rgba(0.0, 0.0, 0.0, 1.0 - alpha)
                    ctx.paint()
                    ctx.restore()

            surf.flush()
            if f in previews:
                surf.write_to_png(previews[f])

            open(curr_raw, "wb").write(bytes(surf.get_data()))
            enc_out = subprocess.check_output([enc_bin, str(W * H), prev_raw, curr_raw, next_raw])
            ani.write(enc_out)
            os.replace(next_raw, prev_raw)

            if (f + 1) % 24 == 0 or f == NUM_FRAMES - 1:
                print(f"  [video] Encoded frame {f + 1:3d}/{NUM_FRAMES} (t={f/FPS:.2f}s)")

    for fn in os.listdir(enc_dir):
        os.remove(os.path.join(enc_dir, fn))
    os.rmdir(enc_dir)

    sz = os.path.getsize(OUT_ANI)
    print(f"[video] Wrote HD master {OUT_ANI} ({sz:,} B = {sz/1048576:.2f} MiB, {NUM_FRAMES} frames @ {FPS}fps)")


if __name__ == "__main__":
    prepare_authentic_wav()
    build_authentic_ani()
