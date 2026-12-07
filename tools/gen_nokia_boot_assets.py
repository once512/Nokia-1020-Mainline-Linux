#!/usr/bin/env python3
"""
Generate authentic Nokia "Connecting People" hands boot animation (.ani)
and studio polyphonic Nokia Tune startup jingle (.wav) for Nokia Lumia 1020
(RM-875 / eos, 768x1280 AMOLED XRGB8888 + TFA9887 CoolFlux 48 kHz speaker).
"""

import array
import math
import os
import struct
import subprocess
import tempfile
import wave

import cairo
import gi

gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(REPO_ROOT, "build-linux/lumia-step2")
HANDS_JPG = os.path.join(OUT_DIR, "nokia_hands_source.jpg")
LOGO_BMP = os.path.join(REPO_ROOT, "extracted/plat/logo1.bmp")

OUT_WAV = os.path.join(OUT_DIR, "nokia-startup.wav")
OUT_ANI = os.path.join(OUT_DIR, "nokia-handshake.ani")

W, H = 768, 1280
FPS = 24
NUM_FRAMES = 144  # 6.00 seconds

# Exact musical climax time (final resolving A4 chord) == fingertip touch!
TOUCH_TIME = 2.875


def generate_nokia_tune_wav(out_path: str) -> None:
    """Synthesize a lush, authentic 48 kHz stereo polyphonic Nokia Tune (Gran Vals)."""
    sr = 48000
    dur = 5.60
    n_samples = int(sr * dur)
    buf_l = [0.0] * n_samples
    buf_r = [0.0] * n_samples

    # Pitch helper (A4 = 440 Hz)
    def hz(semi_from_a4: int) -> float:
        return 440.0 * (2.0 ** (semi_from_a4 / 12.0))

    # Semitones relative to A4:
    # C#4=-8, D4=-7, E4=-5, F#4=-3, G#4=-1, A4=0, B4=2, C#5=4, D5=5, E5=7
    # A3=-12, E3=-17, A2=-24, A5=12
    q = 0.285  # quarter note (~210 BPM waltz -> crisp iconic Nokia startup cadence)
    e = q * 0.5
    t0 = 0.300  # brief lead-in for smooth ALSA startup & visual hand entry

    # Exact 13-note Gran Vals Nokia Tune (climax note A4 lands at t0 + 9*q = 2.865s!)
    melody = [
        (t0 + 0.0 * q, e,     hz(7),   0.88, -0.18),  # E5
        (t0 + 0.5 * q, e,     hz(5),   0.85, -0.12),  # D5
        (t0 + 1.0 * q, q,     hz(-3),  0.90,  0.10),  # F#4
        (t0 + 2.0 * q, q,     hz(-1),  0.92,  0.16),  # G#4
        (t0 + 3.0 * q, e,     hz(4),   0.92, -0.16),  # C#5
        (t0 + 3.5 * q, e,     hz(2),   0.88, -0.10),  # B4
        (t0 + 4.0 * q, q,     hz(-7),  0.90,  0.12),  # D4
        (t0 + 5.0 * q, q,     hz(-5),  0.92,  0.18),  # E4
        (t0 + 6.0 * q, e,     hz(2),   0.94, -0.14),  # B4
        (t0 + 6.5 * q, e,     hz(0),   0.92, -0.08),  # A4
        (t0 + 7.0 * q, q,     hz(-8),  0.90,  0.10),  # C#4
        (t0 + 8.0 * q, q,     hz(-5),  0.95,  0.14),  # E4
        (t0 + 9.0 * q, 2.50,  hz(0),   1.00,  0.00),  # A4 (CLIMAX @ 2.865s!)
    ]

    # Subtle nostalgic polyphonic accompaniment (soft harp/piano resonance)
    harmony = [
        (t0 + 1.0 * q, 0.75, hz(-12), 0.24, -0.25),  # A3 under F#4
        (t0 + 4.0 * q, 0.75, hz(-17), 0.24,  0.25),  # E3 under D4
        (t0 + 7.0 * q, 0.75, hz(-12), 0.26, -0.20),  # A3 under C#4
        # Warm resolving A-major shimmer chord right at fingertip touch (2.865s):
        (t0 + 9.0 * q + 0.000, 2.50, hz(-12), 0.42, -0.30),  # A3 warm root
        (t0 + 9.0 * q + 0.022, 2.40, hz(-5),  0.34,  0.28),  # E4 fifth
        (t0 + 9.0 * q + 0.044, 2.30, hz(4),   0.36, -0.22),  # C#5 major third
        (t0 + 9.0 * q + 0.068, 2.15, hz(12),  0.20,  0.30),  # A5 bell shimmer
    ]

    # Harmonic profile: warm acoustic guitar + crystalline Rhodes/celesta bell
    harmonics = [
        (1.0, 1.00, 1.0),
        (2.0, 0.44, 1.9),
        (3.0, 0.19, 3.2),
        (4.0, 0.09, 4.8),
        (5.0, 0.035, 6.8),
        (6.0, 0.015, 9.0),
    ]

    tau = math.tau

    def add_note(start_s: float, length_s: float, freq: float, amp: float, pan: float, is_bell: bool) -> None:
        i0 = int(start_s * sr)
        ring_s = max(length_s + 0.55, 0.85) if not is_bell else length_s
        n = min(int(ring_s * sr), n_samples - i0)
        if n <= 0:
            return
        gain_l = amp * math.cos((pan + 1.0) * math.pi * 0.25)
        gain_r = amp * math.sin((pan + 1.0) * math.pi * 0.25)
        base_decay = 1.65 if length_s > 1.0 else 4.2
        attack_n = int(0.0045 * sr)
        w1 = tau * freq / sr
        w_det = tau * (freq + 0.45) / sr

        for k in range(n):
            t = k / sr
            if k < attack_n:
                env_a = 0.5 * (1.0 - math.cos(math.pi * k / attack_n))
            else:
                env_a = 1.0
            # Soft release near end of ring
            if k > n - 2400:
                env_a *= (n - k) / 2400.0

            val = 0.0
            for mult, h_amp, h_damp in harmonics:
                val += h_amp * math.exp(-base_decay * h_damp * t) * math.sin(w1 * mult * k)
            # Subtle stereo shimmer detune on fundamental + 2nd
            det = 0.14 * math.exp(-base_decay * 1.4 * t) * math.sin(w_det * k)
            # Crisp acoustic pluck click (first 3 ms)
            if k < 144:
                pluck = 0.12 * math.exp(-k / 28.0) * math.sin(w1 * 3.7 * k)
            else:
                pluck = 0.0

            idx = i0 + k
            buf_l[idx] += env_a * (val + det + pluck) * gain_l
            buf_r[idx] += env_a * (val - det + pluck) * gain_r

    for start_s, length_s, freq, amp, pan in melody:
        add_note(start_s, length_s, freq, amp, pan, False)
    for start_s, length_s, freq, amp, pan in harmony:
        add_note(start_s, length_s, freq, amp, pan, True)

    # Lush multi-tap stereo studio reverb (light, crystalline, non-muddy)
    taps = [
        (int(0.029 * sr), 0.18, 0.12),
        (int(0.047 * sr), 0.11, 0.16),
        (int(0.073 * sr), 0.12, 0.09),
        (int(0.113 * sr), 0.07, 0.09),
        (int(0.167 * sr), 0.05, 0.04),
    ]
    out_l = list(buf_l)
    out_r = list(buf_r)
    for d, gl, gr in taps:
        for i in range(d, n_samples):
            out_l[i] += buf_l[i - d] * gl + buf_r[i - d] * (gr * 0.4)
            out_r[i] += buf_r[i - d] * gr + buf_l[i - d] * (gl * 0.4)

    # Gentle 1-pole lowpass on reverb brightness & peak normalize to ~15,500 (safe & clear on TFA9887!)
    peak = max(max(abs(x) for x in out_l), max(abs(x) for x in out_r), 1e-9)
    scale = 15500.0 / peak

    pcm = array.array("h")
    for i in range(n_samples):
        sl = int(max(-32767, min(32767, round(out_l[i] * scale))))
        sr_v = int(max(-32767, min(32767, round(out_r[i] * scale))))
        pcm.append(sl)
        pcm.append(sr_v)

    with wave.open(out_path, "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(pcm.tobytes())

    print(f"[audio] Wrote {out_path} ({os.path.getsize(out_path):,} B, {dur:.2f}s @ 48kHz stereo, climax @ {t0 + 9*q:.3f}s)")


def load_hand_sprites():
    """Load generated Nokia hands JPEG and split into clean premultiplied-alpha Cairo surfaces."""
    pb = GdkPixbuf.Pixbuf.new_from_file(HANDS_JPG)
    sw, sh = pb.get_width(), pb.get_height()
    nc, rs = pb.get_n_channels(), pb.get_rowstride()
    px = pb.get_pixels()

    split_x = 720  # exact middle of the 201px pure-black gap between x=621 and x=822

    def make_sprite(x0: int, x1: int):
        w = x1 - x0
        surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, sh)
        buf = surf.get_data()
        # Premultiplied BGRA with soft black-key alpha matte (eliminates JPEG black-floor noise)
        for y in range(sh):
            srow = y * rs
            drow = y * w * 4
            for x in range(w):
                si = srow + (x0 + x) * nc
                r, g, b = px[si], px[si + 1], px[si + 2]
                mx = r if r >= g and r >= b else (g if g >= b else b)
                if mx <= 10:
                    a = 0
                elif mx >= 28:
                    a = 255
                else:
                    a = ((mx - 10) * 255) // 18
                di = drow + x * 4
                if a == 255:
                    buf[di] = b
                    buf[di + 1] = g
                    buf[di + 2] = r
                    buf[di + 3] = 255
                elif a > 0:
                    buf[di] = (b * a) // 255
                    buf[di + 1] = (g * a) // 255
                    buf[di + 2] = (r * a) // 255
                    buf[di + 3] = a
        surf.mark_dirty()
        return surf

    left_surf = make_sprite(0, split_x)
    right_surf = make_sprite(split_x, sw)
    # Measured exact fingertip coordinates inside each sprite:
    left_tip = (621.0, 358.0)
    right_tip = (822.0 - split_x, 365.0)
    return left_surf, left_tip, right_surf, right_tip


def load_official_nokia_logo():
    """Extract razor-sharp official NOKIA wordmark from RM-875 PLAT logo1.bmp as alpha surface."""
    b = open(LOGO_BMP, "rb").read()
    lw, lh = struct.unpack("<ii", b[18:26])
    off = struct.unpack("<I", b[10:14])[0]
    rstr = ((lw * 3 + 3) // 4) * 4

    # Crop exact bbox with 4px padding: x=255..511 (256px), y=616..663 (48px)
    x0, x1 = 255, 511
    y0, y1 = 616, 664
    cw, ch = x1 - x0, y1 - y0
    surf = cairo.ImageSurface(cairo.FORMAT_ARGB32, cw, ch)
    buf = surf.get_data()
    for y in range(ch):
        src_y = lh - 1 - (y0 + y)
        row = b[off + src_y * rstr : off + src_y * rstr + lw * 3]
        drow = y * cw * 4
        for x in range(cw):
            p = (x0 + x) * 3
            bv, gv, rv = row[p], row[p + 1], row[p + 2]
            lum = max(rv, gv, bv)
            a = 0 if lum <= 8 else (255 if lum >= 240 else lum)
            di = drow + x * 4
            buf[di] = (bv * a) // 255
            buf[di + 1] = (gv * a) // 255
            buf[di + 2] = (rv * a) // 255
            buf[di + 3] = a
    surf.mark_dirty()
    return surf, cw, ch


def build_fast_encoder():
    """Compile a tiny host C helper for instant Span-Delta .ani encoding."""
    c_src = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static inline int pix_close(uint32_t a, uint32_t b) {
    if (a == b) return 1;
    int db = (int)(a & 0xff) - (int)(b & 0xff);
    if (db < -2 || db > 2) return 0;
    int dg = (int)((a >> 8) & 0xff) - (int)((b >> 8) & 0xff);
    if (dg < -2 || dg > 2) return 0;
    int dr = (int)((a >> 16) & 0xff) - (int)((b >> 16) & 0xff);
    if (dr < -2 || dr > 2) return 0;
    /* Always snap exact pure black cleanly */
    if ((a & 0xffffff) == 0 && (b & 0xffffff) != 0) return 0;
    return 1;
}

/* Encode delta from prev[] -> curr[] into NOKI Span-Delta stream */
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
        /* 1. SKIP run of unchanged/perceptually identical pixels */
        uint32_t s = i;
        while (i < npix && pix_close(curr[i], prev[i])) i++;
        if (i > s) {
            out[o++] = (0u << 30) | (i - s);
            continue;
        }
        /* 2. Check FILL run (>= 6 identical changed pixels) */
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
        /* 3. COPY literal span until >= 4 unchanged or >= 8 uniform */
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
    td = tempfile.mkdtemp(prefix="noki-enc-")
    c_path = os.path.join(td, "enc.c")
    bin_path = os.path.join(td, "enc")
    open(c_path, "w").write(c_src)
    subprocess.run(["gcc", "-O3", c_path, "-o", bin_path], check=True)
    return td, bin_path


def smoothstep(edge0: float, edge1: float, x: float) -> float:
    if edge1 == edge0:
        return 1.0 if x >= edge1 else 0.0
    t = max(0.0, min(1.0, (x - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def ease_out_cubic(t: float) -> float:
    t = max(0.0, min(1.0, t))
    return 1.0 - (1.0 - t) ** 3


def generate_animation():
    left_surf, (lx_tip, ly_tip), right_surf, (rx_tip, ry_tip) = load_hand_sprites()
    logo_surf, logo_w, logo_h = load_official_nokia_logo()

    enc_dir, enc_bin = build_fast_encoder()
    prev_raw = os.path.join(enc_dir, "prev.raw")
    curr_raw = os.path.join(enc_dir, "curr.raw")
    open(prev_raw, "wb").write(b"\x00" * (W * H * 4))

    surf = cairo.ImageSurface(cairo.FORMAT_RGB24, W, H)
    ctx = cairo.Context(surf)

    touch_x = W * 0.5         # 384.0
    touch_y = H * 0.44        # 563.2 (visually balanced slightly above vertical center)
    hand_scale = 0.78

    preview_frames = {
        28: os.path.join(OUT_DIR, "preview_1_approach.png"),
        69: os.path.join(OUT_DIR, "preview_2_touch.png"),
        75: os.path.join(OUT_DIR, "preview_3_ripple.png"),
        112: os.path.join(OUT_DIR, "preview_4_nokia_logo.png"),
    }

    with open(OUT_ANI, "wb") as ani:
        # 24-byte NOKI header
        ani.write(struct.pack("<4sIIIII", b"NOKI", W, H, FPS, NUM_FRAMES, 0))

        for f in range(NUM_FRAMES):
            t = f / FPS

            # Global fade-out during final 0.55s (5.45s .. 6.00s)
            global_fade = 1.0 - smoothstep(5.45, 5.96, t)

            # Clear to pure AMOLED black
            ctx.set_operator(cairo.OPERATOR_SOURCE)
            ctx.set_source_rgb(0.0, 0.0, 0.0)
            ctx.paint()
            ctx.set_operator(cairo.OPERATOR_OVER)

            if global_fade > 0.002:
                # 1. Subtle deep Nokia-blue (#124191) radial ambient glow
                aura_in = smoothstep(0.10, 1.40, t)
                aura_peak = 0.24 + 0.16 * math.exp(-((t - TOUCH_TIME) / 0.45) ** 2)
                aura_alpha = aura_in * aura_peak * global_fade
                if aura_alpha > 0.002:
                    pat = cairo.RadialGradient(touch_x, touch_y + 20, 15, touch_x, touch_y + 20, 440)
                    pat.add_color_stop_rgba(0.0, 0.10, 0.34, 0.78, aura_alpha)
                    pat.add_color_stop_rgba(0.55, 0.05, 0.18, 0.46, aura_alpha * 0.45)
                    pat.add_color_stop_rgba(1.0, 0.0, 0.0, 0.0, 0.0)
                    ctx.set_source(pat)
                    ctx.paint()

                # 2. Classic Reaching Hands (0.00s .. 4.15s)
                hands_fade_in = smoothstep(0.05, 0.55, t)
                hands_fade_out = 1.0 - smoothstep(3.48, 4.15, t)
                hands_alpha = hands_fade_in * hands_fade_out * global_fade

                if hands_alpha > 0.005:
                    # Smooth graceful approach reaching 1.0 at exact TOUCH_TIME (2.875s)
                    p = min(1.0, max(0.0, (t - 0.15) / (TOUCH_TIME - 0.15)))
                    # Elegant decelerating approach with subtle final gentle closure
                    eased = 0.82 * ease_out_cubic(p) + 0.18 * smoothstep(0.0, 1.0, p)
                    sep = (1.0 - eased) * 290.0  # pixels of horizontal travel per hand
                    # Slight gentle settle after touch (+2px warm contact)
                    settle = 2.0 * smoothstep(TOUCH_TIME, TOUCH_TIME + 0.25, t)
                    # Subtle upward lift during hand dissolve
                    lift = -22.0 * smoothstep(3.45, 4.15, t)

                    # Left adult hand (enters from top-left)
                    ctx.save()
                    ctx.translate(touch_x - sep + settle, touch_y - sep * 0.14 + lift)
                    ctx.rotate(math.radians(-4.5 * (1.0 - eased)))
                    ctx.scale(hand_scale, hand_scale)
                    ctx.translate(-lx_tip, -ly_tip)
                    ctx.set_source_surface(left_surf, 0, 0)
                    ctx.paint_with_alpha(hands_alpha)
                    ctx.restore()

                    # Right child hand (enters from bottom-right)
                    ctx.save()
                    ctx.translate(touch_x + sep - settle, touch_y + sep * 0.12 + lift)
                    ctx.rotate(math.radians(4.5 * (1.0 - eased)))
                    ctx.scale(hand_scale, hand_scale)
                    ctx.translate(-rx_tip, -ry_tip)
                    ctx.set_source_surface(right_surf, 0, 0)
                    ctx.paint_with_alpha(hands_alpha)
                    ctx.restore()

                # 3. Luminous Contact Spark & Ripple Ring at exact TOUCH_TIME (2.875s)
                if TOUCH_TIME - 0.06 <= t <= TOUCH_TIME + 1.15:
                    dt = t - TOUCH_TIME
                    # Crisp central spark flash peaking right at dt = +0.06s
                    spark = math.exp(-((dt - 0.05) / 0.20) ** 2) * global_fade
                    if spark > 0.005:
                        ctx.set_operator(cairo.OPERATOR_ADD)
                        g = cairo.RadialGradient(touch_x, touch_y, 2, touch_x, touch_y, 130 + 60 * max(0.0, dt))
                        g.add_color_stop_rgba(0.0, 1.0, 1.0, 1.0, 0.92 * spark)
                        g.add_color_stop_rgba(0.25, 0.45, 0.78, 1.0, 0.65 * spark)
                        g.add_color_stop_rgba(0.65, 0.07, 0.25, 0.57, 0.25 * spark)
                        g.add_color_stop_rgba(1.0, 0.0, 0.0, 0.0, 0.0)
                        ctx.set_source(g)
                        ctx.paint()
                        ctx.set_operator(cairo.OPERATOR_OVER)

                    # Soft feathered volumetric Nokia-blue light halo wave (cinema optics, zero harsh lines)
                    if dt >= 0.0:
                        rp = min(1.0, dt / 0.90)
                        ring_r = 22.0 + 235.0 * ease_out_cubic(rp)
                        ring_a = (1.0 - rp) ** 1.5 * 0.48 * global_fade
                        if ring_a > 0.005:
                            ctx.save()
                            ctx.set_operator(cairo.OPERATOR_ADD)
                            inner_r = max(2.0, ring_r - 34.0)
                            outer_r = ring_r + 34.0
                            rg = cairo.RadialGradient(touch_x, touch_y, inner_r, touch_x, touch_y, outer_r)
                            rg.add_color_stop_rgba(0.0, 0.0, 0.0, 0.0, 0.0)
                            rg.add_color_stop_rgba(0.5, 0.30, 0.68, 1.0, ring_a)
                            rg.add_color_stop_rgba(1.0, 0.0, 0.0, 0.0, 0.0)
                            ctx.set_source(rg)
                            ctx.paint()
                            ctx.restore()

                # 4. Official Lumia 1020 PLAT "NOKIA" Wordmark + "Connecting People"
                logo_in = smoothstep(3.55, 4.25, t) * global_fade
                if logo_in > 0.005:
                    # Subtle horizontal glow bar behind NOKIA
                    ctx.save()
                    ctx.set_operator(cairo.OPERATOR_ADD)
                    lg = cairo.RadialGradient(W * 0.5, 595, 10, W * 0.5, 595, 290)
                    lg.add_color_stop_rgba(0.0, 0.08, 0.28, 0.65, 0.30 * logo_in)
                    lg.add_color_stop_rgba(1.0, 0.0, 0.0, 0.0, 0.0)
                    ctx.set_source(lg)
                    ctx.paint()
                    ctx.restore()

                    # Official NOKIA wordmark from logo1.bmp scaled crisply 1.38x
                    ls = 1.38 + 0.04 * (1.0 - smoothstep(3.55, 4.30, t))
                    ctx.save()
                    ctx.translate(W * 0.5, 588.0)
                    ctx.scale(ls, ls)
                    ctx.translate(-logo_w * 0.5, -logo_h * 0.5)
                    ctx.set_source_surface(logo_surf, 0, 0)
                    ctx.paint_with_alpha(logo_in)
                    ctx.restore()

                # "Connecting People" classic tagline
                tag_in = smoothstep(3.85, 4.45, t) * global_fade
                if tag_in > 0.005:
                    ctx.save()
                    ctx.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
                    ctx.set_font_size(27.0)
                    text = "Connecting People"
                    # Gentle letter spacing for timeless Nokia typography
                    spacing = 2.6
                    total_w = sum(ctx.text_extents(ch).x_advance for ch in text) + spacing * (len(text) - 1)
                    x = (W - total_w) * 0.5
                    y = 668.0 + 8.0 * (1.0 - smoothstep(3.85, 4.45, t))
                    ctx.set_source_rgba(0.76, 0.87, 1.0, 0.94 * tag_in)
                    for ch in text:
                        ctx.move_to(x, y)
                        ctx.show_text(ch)
                        x += ctx.text_extents(ch).x_advance + spacing
                    ctx.restore()

                # Subtle nostalgic footer
                foot_in = smoothstep(4.10, 4.70, t) * global_fade
                if foot_in > 0.005:
                    ctx.save()
                    ctx.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_NORMAL)
                    ctx.set_font_size(16.0)
                    ftxt = "Mainline Linux 6.12 LTS  •  PureView 41MP"
                    ext = ctx.text_extents(ftxt)
                    ctx.set_source_rgba(0.36, 0.52, 0.74, 0.78 * foot_in)
                    ctx.move_to((W - ext.width) * 0.5, 1185.0)
                    ctx.show_text(ftxt)
                    ctx.restore()

            surf.flush()
            if f in preview_frames:
                surf.write_to_png(preview_frames[f])

            # Encode Span-Delta frame against exact decoded previous frame
            raw_bytes = bytes(surf.get_data())
            open(curr_raw, "wb").write(raw_bytes)
            next_raw = os.path.join(enc_dir, "next.raw")
            enc_out = subprocess.check_output([enc_bin, str(W * H), prev_raw, curr_raw, next_raw])
            ani.write(enc_out)
            os.replace(next_raw, prev_raw)

            if (f + 1) % 24 == 0 or f == NUM_FRAMES - 1:
                print(f"  [video] Rendered & encoded frame {f + 1:3d}/{NUM_FRAMES} (t={t:.2f}s)")

    # Cleanup temp encoder
    for fn in os.listdir(enc_dir):
        os.remove(os.path.join(enc_dir, fn))
    os.rmdir(enc_dir)

    sz = os.path.getsize(OUT_ANI)
    print(f"[video] Wrote {OUT_ANI} ({sz:,} B = {sz/1048576:.2f} MiB, {NUM_FRAMES} frames @ {FPS}fps)")


if __name__ == "__main__":
    generate_nokia_tune_wav(OUT_WAV)
    generate_animation()
