#!/usr/bin/env python3
"""
Nokia Lumia 1020 (Galileo2 0x21C7) MIPI RAW10 -> DNG & sRGB PNG Converter.
Supports 320x240, 3864x2684 (10.4 MP 2x2 binned), and 7728x5368 (41 MP full).
Bayer order verified on silicon (reg 0x0006 == 0): GRBG.
"""

import argparse
import os
import struct
import subprocess
import tempfile
import zlib

C_DEBAYER = r"""
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 6) return 1;
    const char *in_path = argv[1];
    const char *ppm_path = argv[2];
    const char *raw16_path = argv[3];
    int W = atoi(argv[4]);
    int H = atoi(argv[5]);
    int stride = ((W * 10 / 8) + 7) & ~7;
    int flip180 = (argc >= 7) ? atoi(argv[6]) : 0;

    FILE *fi = fopen(in_path, "rb");
    if (!fi) { perror("fopen in"); return 2; }
    uint8_t *buf = malloc((size_t)stride * H);
    if (!buf) return 3;
    if (fread(buf, 1, (size_t)stride * H, fi) != (size_t)stride * H) {
        fprintf(stderr, "short read\n");
        return 4;
    }
    fclose(fi);

    uint16_t *img = malloc((size_t)W * H * sizeof(uint16_t));
    if (!img) return 5;

    double sum[4] = {0, 0, 0, 0};
    long cnt[4] = {0, 0, 0, 0};
    uint16_t gmin = 1023, gmax = 0;

    for (int y = 0; y < H; y++) {
        const uint8_t *row = buf + (size_t)y * stride;
        for (int x = 0; x < W; x += 4) {
            const uint8_t *p = row + (x / 4) * 5;
            uint8_t lsb = p[4];
            uint16_t v[4];
            v[0] = ((uint16_t)p[0] << 2) | ((lsb >> 0) & 3);
            v[1] = ((uint16_t)p[1] << 2) | ((lsb >> 2) & 3);
            v[2] = ((uint16_t)p[2] << 2) | ((lsb >> 4) & 3);
            v[3] = ((uint16_t)p[3] << 2) | ((lsb >> 6) & 3);
            for (int k = 0; k < 4; k++) {
                int xx = x + k;
                int dy = flip180 ? (H - 1 - y) : y;
                int dx = flip180 ? (W - 1 - xx) : xx;
                img[(size_t)dy * W + dx] = v[k];
                if (v[k] < gmin) gmin = v[k];
                if (v[k] > gmax) gmax = v[k];
                int c = ((dy & 1) << 1) | (dx & 1);
                sum[c] += v[k];
                cnt[c]++;
            }
        }
    }
    free(buf);

    /* Save unpacked 16-bit LE Bayer plane for DNG assembly */
    if (raw16_path[0] && raw16_path[0] != '-') {
        FILE *fr = fopen(raw16_path, "wb");
        if (fr) {
            fwrite(img, sizeof(uint16_t), (size_t)W * H, fr);
            fclose(fr);
        }
    }

    /* GRBG: (0,0)=Gr, (0,1)=R, (1,0)=B, (1,1)=Gb (180-deg flip keeps GRBG if W,H even? Wait:
       (H-1-y, W-1-x) flips (0,0)->(1,1)=Gb, (0,1)->(1,0)=B, (1,0)->(0,1)=R, (1,1)->(0,0)=Gr -> BGGR!
       Actually if flip180: (0,0) was (H-1,W-1)=Gb, (0,1) was (H-1,W-2)=B, (1,0) was (H-2,W-1)=R, (1,1) was (H-2,W-2)=Gr -> GB/RG?
       Wait: odd row=Gb/B: (H-1) is odd (since H even), (W-1) is odd -> (1,1)=Gb! (H-1, W-2)=(1,0)=B! (H-2,W-1)=(0,1)=R! (H-2,W-2)=(0,0)=Gr!
       So 180-deg flip maps: (0,0)=Gb, (0,1)=B, (1,0)=R, (1,1)=Gr -> GBRG! */
    const double bl = 64.0;
    double m00 = sum[0] / cnt[0], m01 = sum[1] / cnt[1];
    double m10 = sum[2] / cnt[2], m11 = sum[3] / cnt[3];
    double mG = 0.5 * ((m00 - bl) + (m11 - bl));
    double mR = (flip180 ? m10 : m01) - bl;
    double mB = (flip180 ? m01 : m10) - bl;
    if (mG < 1.0) mG = 1.0;
    if (mR < 1.0) mR = 1.0;
    if (mB < 1.0) mB = 1.0;
    double gR = mG / mR;
    double gB = mG / mB;
    if (gR > 4.0) gR = 4.0;
    if (gB > 4.0) gB = 4.0;

    /* 2x2 half-res demosaic (ultra clean, zero zippering, fast!) */
    int outW = W / 2, outH = H / 2;
    /* Build 10-bit histogram on G for 99.5% auto-exposure stretch */
    long hist[1024] = {0};
    for (int y = 0; y < outH; y++) {
        for (int x = 0; x < outW; x++) {
            uint16_t gr = img[(size_t)(2*y)*W + (2*x)];
            uint16_t gb = img[(size_t)(2*y+1)*W + (2*x+1)];
            int g = ((int)gr + (int)gb) / 2;
            if (g < 0) g = 0;
            if (g > 1023) g = 1023;
            hist[g]++;
        }
    }
    long target = (long)((double)outW * outH * 0.995);
    long acc = 0;
    int p995 = 1023;
    for (int i = 0; i < 1024; i++) {
        acc += hist[i];
        if (acc >= target) { p995 = i; break; }
    }
    double scale = (double)p995 - bl;
    if (scale < 20.0) scale = 20.0;

    printf("STATS min=%u max=%u m00=%.2f m01=%.2f m10=%.2f m11=%.2f gR=%.3f gB=%.3f p995=%d scale=%.1f\n",
           gmin, gmax, m00, m01, m10, m11, gR, gB, p995, scale);

    uint8_t *rgb = malloc((size_t)outW * outH * 3);
    if (!rgb) return 6;
    for (int y = 0; y < outH; y++) {
        const uint16_t *r0 = img + (size_t)(2*y) * W;
        const uint16_t *r1 = img + (size_t)(2*y + 1) * W;
        uint8_t *dst = rgb + (size_t)y * outW * 3;
        for (int x = 0; x < outW; x++) {
            double c00 = r0[2*x] - bl;
            double c01 = r0[2*x + 1] - bl;
            double c10 = r1[2*x] - bl;
            double c11 = r1[2*x + 1] - bl;
            double G = 0.5 * (c00 + c11);
            double R = (flip180 ? c10 : c01) * gR;
            double B = (flip180 ? c01 : c10) * gB;
            double vals[3] = { R, G, B };
            for (int k = 0; k < 3; k++) {
                double v = vals[k] / scale;
                if (v < 0.0) v = 0.0;
                if (v > 1.0) v = 1.0;
                /* sRGB transfer */
                double s = (v <= 0.0031308) ? (12.92 * v) : (1.055 * pow(v, 1.0 / 2.4) - 0.055);
                int iv = (int)(s * 255.0 + 0.5);
                if (iv < 0) iv = 0;
                if (iv > 255) iv = 255;
                dst[3*x + k] = (uint8_t)iv;
            }
        }
    }

    FILE *fo = fopen(ppm_path, "wb");
    if (!fo) { perror("fopen ppm"); return 7; }
    fprintf(fo, "P6\n%d %d\n255\n", outW, outH);
    fwrite(rgb, 1, (size_t)outW * outH * 3, fo);
    fclose(fo);
    free(rgb);
    free(img);
    return 0;
}
"""


def write_png_from_ppm(ppm_path: str, png_path: str):
    with open(ppm_path, "rb") as f:
        magic = f.readline().strip()
        assert magic == b"P6"
        w, h = map(int, f.readline().split())
        maxv = int(f.readline().strip())
        assert maxv == 255
        pixels = f.read(w * h * 3)
    scan = bytearray()
    row_bytes = w * 3
    for y in range(h):
        scan.append(0)
        scan.extend(pixels[y * row_bytes : (y + 1) * row_bytes])

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(scan), 6)) + chunk(b"IEND", b"")
    with open(png_path, "wb") as f:
        f.write(png)


def write_dng(raw16_path: str, dng_path: str, width: int, height: int, gR: float, gB: float, flip180: bool):
    raw16 = open(raw16_path, "rb").read()
    assert len(raw16) == width * height * 2

    # Build minimal valid DNG 1.4 (uncompressed 16-bit Bayer CFA, Little-Endian TIFF)
    # Tags must be in ascending numerical order!
    make = b"Nokia\x00"
    model = b"Lumia 1020 (Mainline Linux 6.12)\x00"
    sw = b"lumia-galileo2-probe\x00"

    # CFA pattern: GRBG = [1,0,2,1], if flip180 -> GBRG = [1,2,0,1]
    cfa_pat = bytes([1, 2, 0, 1]) if flip180 else bytes([1, 0, 2, 1])

    # D65 approximate sRGB-to-camera color matrix (scaled *10000)
    cm1 = [
        (7500, 10000), (-2000, 10000), (-500, 10000),
        (-3500, 10000), (11500, 10000), (2000, 10000),
        (-500, 10000), (1500, 10000), (6500, 10000),
    ]
    as_shot = [
        (int(round(10000 / gR)), 10000),
        (10000, 10000),
        (int(round(10000 / gB)), 10000),
    ]

    entries = []
    extra = bytearray()
    header_size = 8

    # Placeholder count; we'll compute exact offsets after knowing number of tags
    def build_ifd(data_base: int, strip_offset: int):
        ex = bytearray()
        ents = []

        def add_entry(tag, typ, cnt, val_bytes):
            if len(val_bytes) <= 4:
                ents.append(struct.pack("<HHII", tag, typ, cnt, struct.unpack("<I", val_bytes.ljust(4, b"\x00"))[0]))
            else:
                off = data_base + len(ex)
                ex.extend(val_bytes)
                if len(ex) & 1:
                    ex.append(0)
                ents.append(struct.pack("<HHII", tag, typ, cnt, off))

        add_entry(254, 4, 1, struct.pack("<I", 0))                 # NewSubfileType = full image
        add_entry(256, 4, 1, struct.pack("<I", width))             # ImageWidth
        add_entry(257, 4, 1, struct.pack("<I", height))            # ImageLength
        add_entry(258, 3, 1, struct.pack("<H", 16))                # BitsPerSample = 16
        add_entry(259, 3, 1, struct.pack("<H", 1))                 # Compression = None
        add_entry(262, 3, 1, struct.pack("<H", 32803))             # PhotometricInterpretation = CFA
        add_entry(271, 2, len(make), make)                         # Make
        add_entry(272, 2, len(model), model)                       # Model
        add_entry(273, 4, 1, struct.pack("<I", strip_offset))      # StripOffsets
        add_entry(274, 3, 1, struct.pack("<H", 1))                 # Orientation = Normal
        add_entry(277, 3, 1, struct.pack("<H", 1))                 # SamplesPerPixel = 1
        add_entry(278, 4, 1, struct.pack("<I", height))            # RowsPerStrip
        add_entry(279, 4, 1, struct.pack("<I", len(raw16)))        # StripByteCounts
        add_entry(284, 3, 1, struct.pack("<H", 1))                 # PlanarConfiguration = Chunky
        add_entry(305, 2, len(sw), sw)                             # Software
        add_entry(33421, 3, 2, struct.pack("<HH", 2, 2))           # CFARepeatPatternDim
        add_entry(33422, 1, 4, cfa_pat)                            # CFAPattern
        add_entry(50706, 1, 4, bytes([1, 4, 0, 0]))                # DNGVersion 1.4.0.0
        add_entry(50707, 1, 4, bytes([1, 1, 0, 0]))                # DNGBackwardVersion
        add_entry(50708, 2, len(model), model)                     # UniqueCameraModel
        add_entry(50714, 3, 1, struct.pack("<H", 64))              # BlackLevel = 64
        add_entry(50717, 4, 1, struct.pack("<I", 1023))            # WhiteLevel = 1023
        add_entry(50721, 10, 9, b"".join(struct.pack("<ii", n, d) for n, d in cm1))  # ColorMatrix1
        add_entry(50728, 5, 3, b"".join(struct.pack("<II", n, d) for n, d in as_shot))  # AsShotNeutral
        add_entry(50778, 3, 1, struct.pack("<H", 21))              # CalibrationIlluminant1 = D65

        ifd = struct.pack("<H", len(ents)) + b"".join(ents) + struct.pack("<I", 0)
        return ifd, ex

    ifd0, ex0 = build_ifd(0, 0)
    data_base = header_size + len(ifd0)
    strip_off = (data_base + len(ex0) + 15) & ~15
    ifd, ex = build_ifd(data_base, strip_off)
    pad = b"\x00" * (strip_off - (data_base + len(ex)))

    with open(dng_path, "wb") as f:
        f.write(struct.pack("<2sHI", b"II", 42, header_size))
        f.write(ifd)
        f.write(ex)
        f.write(pad)
        f.write(raw16)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input", help="Input MIPI RAW10 file")
    ap.add_argument("--width", type=int, required=True)
    ap.add_argument("--height", type=int, required=True)
    ap.add_argument("--png", required=True)
    ap.add_argument("--dng", default="")
    ap.add_argument("--flip180", action="store_true")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory() as td:
        c_src = os.path.join(td, "debayer.c")
        bin_p = os.path.join(td, "debayer")
        ppm_p = os.path.join(td, "out.ppm")
        r16_p = os.path.join(td, "out.raw16") if args.dng else "-"
        open(c_src, "w").write(C_DEBAYER)
        subprocess.check_call(["gcc", "-O3", c_src, "-lm", "-o", bin_p])
        out = subprocess.check_output(
            [bin_p, args.input, ppm_p, r16_p, str(args.width), str(args.height), "1" if args.flip180 else "0"],
            text=True,
        )
        print(out.strip())
        write_png_from_ppm(ppm_p, args.png)
        print(f"Wrote PNG: {args.png} ({os.path.getsize(args.png)} B)")
        if args.dng:
            kv = dict(tok.split("=") for tok in out.strip().split()[1:])
            write_dng(r16_p, args.dng, args.width, args.height, float(kv["gR"]), float(kv["gB"]), args.flip180)
            print(f"Wrote DNG: {args.dng} ({os.path.getsize(args.dng)} B)")


if __name__ == "__main__":
    main()
