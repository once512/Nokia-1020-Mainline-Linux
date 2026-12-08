// 4x HD Cartoon/UI Upscaler for Nokia Bounce Tales (2008)
// Per-subsprite isolated xBRZ-4x with premultiplied-alpha awareness & smooth gradient blending.
// Build on host:
//   g++ -O3 -std=c++17 tools/xbrz4x_bouncetales.cpp $(pkg-config --cflags --libs Qt6Gui) -o build-linux/bouncetales/xbrz4x_bouncetales
// Usage:
//   xbrz4x_bouncetales <raw_dir> <out_hd_dir> [rects.txt]

#include <QImage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace {

struct RGBA {
    uint8_t r, g, b, a;
};

static inline RGBA fromQRgb(QRgb px) {
    return { uint8_t(qRed(px)), uint8_t(qGreen(px)), uint8_t(qBlue(px)), uint8_t(qAlpha(px)) };
}

static inline QRgb toQRgb(const RGBA &c) {
    return qRgba(c.r, c.g, c.b, c.a);
}

// Perceptual YCbCr + Alpha distance (Zenju xBRZ metric)
static inline double colorDist(const RGBA &c1, const RGBA &c2) {
    // Premultiply RGB by alpha for accurate perceptual difference on sprite edges
    double a1 = c1.a / 255.0;
    double a2 = c2.a / 255.0;
    double r = c1.r * a1 - c2.r * a2;
    double g = c1.g * a1 - c2.g * a2;
    double b = c1.b * a1 - c2.b * a2;

    double y  =  0.2627 * r + 0.6780 * g + 0.0593 * b;
    double cb = -0.13963 * r - 0.36037 * g + 0.50000 * b;
    double cr =  0.50000 * r - 0.45979 * g - 0.04021 * b;

    double dRgb = std::sqrt(y * y + cb * cb + cr * cr);
    double dA   = std::abs(double(c1.a) - double(c2.a));
    // Weight alpha differences strongly so cutout outlines stay razor-sharp
    return std::sqrt(dRgb * dRgb + (dA * 1.25) * (dA * 1.25));
}

// Premultiplied-alpha blend: dst = src * (num/den) + dst * (1 - num/den)
static inline RGBA alphaBlend(const RGBA &dst, const RGBA &src, int num, int den) {
    double w = double(num) / double(den);
    double iw = 1.0 - w;
    double sa = src.a / 255.0;
    double da = dst.a / 255.0;
    double outA = sa * w + da * iw;
    if (outA <= 1e-6) return {0, 0, 0, 0};
    double outR = (src.r * sa * w + dst.r * da * iw) / outA;
    double outG = (src.g * sa * w + dst.g * da * iw) / outA;
    double outB = (src.b * sa * w + dst.b * da * iw) / outA;
    auto clampU8 = [](double v) -> uint8_t {
        int iv = int(std::lround(v));
        return uint8_t(std::clamp(iv, 0, 255));
    };
    return { clampU8(outR), clampU8(outG), clampU8(outB), clampU8(outA * 255.0) };
}

static inline bool eqColor(const RGBA &c1, const RGBA &c2, double tol = 30.0) {
    return colorDist(c1, c2) < tol;
}

// 4x4 output block helper with 90-deg rotation index rot in [0..3]
// Rot=0: BR corner, Rot=1: TR corner, Rot=2: TL corner, Rot=3: BL corner
struct OutBlock4x4 {
    RGBA p[4][4];
    RGBA &at(int rot, int y, int x) {
        switch (rot & 3) {
            case 0: return p[y][x];
            case 1: return p[3 - x][y];
            case 2: return p[3 - y][3 - x];
            default: return p[x][3 - y];
        }
    }
};

// Zenju-style xBRZ 4x kernel on one corner (rotated to bottom-right)
// Local 3x3 + extended 5x5 indices after rotation:
//       a  b  c
//   g   d  e  f  h
//   i   j  k  l  m  (Wait: standard naming:)
// Standard xBRZ 5x5:
//   .  A  B  C  .
//   D  E  F  G  H
//   I  J  K  L  M   (K = center pixel!)
//   N  O  P  Q  R
//   .  S  T  U  .
// Wait - let's use exact standard naming:
//   y-2:    A1 B1 C1
//   y-1: A0  A  B  C C4
//   y  : D0  D  E  F F4   (E = center!)
//   y+1: G0  G  H  I I4
//   y+2:    G5 H5 I5
static void blendCorner4x(OutBlock4x4 &out, int rot,
                          const RGBA &A, const RGBA &B, const RGBA &C,
                          const RGBA &D, const RGBA &E, const RGBA &F,
                          const RGBA &G, const RGBA &H, const RGBA &I,
                          const RGBA &F4, const RGBA &I4, const RGBA &H5, const RGBA &I5,
                          const RGBA &B1, const RGBA &C1, const RGBA &D0, const RGBA &G0) {
    // Check if E already matches F or H -> no corner blend needed
    if (eqColor(E, F, 1.0) && eqColor(E, H, 1.0)) return;
    if (eqColor(E, F, 8.0) || eqColor(E, H, 8.0)) return;

    // Corner dominance weight (diagonal E-I vs F-H)
    auto d = colorDist;
    // Note: in standard xBRZ, for bottom-right corner of E, we test if F and H form a diagonal cutting across E's BR corner!
    double jg = d(E, C) + d(E, G) + d(I, H5) + d(I, F4) + 4.0 * d(H, F);
    double jh = d(H, D) + d(H, I5) + d(F, I4) + d(F, B) + 4.0 * d(E, I);

    // Must favor the F-H diagonal (jh > jg means F-H is closer than E-I!)
    if (jg >= jh) return;

    // Also require F and H to be reasonably similar to each other, and distinct from E
    if (!eqColor(F, H, 45.0)) return;

    // Check dominance ratio (suppress single-pixel noise on flat gradients)
    bool dominant = (3.4 * jg < jh);
    if (!dominant) {
        // Allow gentle blend if strong contrast between E and F/H
        if (d(E, F) < 28.0 || d(E, H) < 28.0) return;
    }

    // Choose blend color: whichever of F or H is closer to E (or average if close)
    RGBA px = (d(E, F) <= d(E, H)) ? F : H;

    // Determine shallow (2:1 horizontal) vs steep (1:2 vertical) line direction
    double distFG = d(F, G);
    double distHC = d(H, C);
    bool haveShallow = (2.2 * distFG <= distHC) && !eqColor(E, G, 20.0) && !eqColor(D, G, 20.0);
    bool haveSteep   = (2.2 * distHC <= distFG) && !eqColor(E, C, 20.0) && !eqColor(B, C, 20.0);

    // Extra sanity: avoid bleeding on 1px checkerboard/dots unless supported by neighbors
    bool doLine = dominant ||
                  (!eqColor(E, A, 25.0) && !eqColor(E, I, 25.0)) ||
                  (eqColor(F, H, 22.0) && (eqColor(F, C, 25.0) || eqColor(H, G, 25.0)));
    if (!doLine) {
        // Gentle 45-degree corner softening only
        out.at(rot, 3, 3) = alphaBlend(out.at(rot, 3, 3), px, 1, 2);
        return;
    }

    if (haveShallow && haveSteep) {
        // Both directions -> strong 45-deg bevel
        out.at(rot, 3, 1) = alphaBlend(out.at(rot, 3, 1), px, 3, 4);
        out.at(rot, 2, 2) = alphaBlend(out.at(rot, 2, 2), px, 1, 4);
        out.at(rot, 1, 3) = alphaBlend(out.at(rot, 1, 3), px, 3, 4);
        out.at(rot, 3, 0) = alphaBlend(out.at(rot, 3, 0), px, 1, 4);
        out.at(rot, 0, 3) = alphaBlend(out.at(rot, 0, 3), px, 1, 4);
        out.at(rot, 2, 3) = px;
        out.at(rot, 3, 2) = px;
        out.at(rot, 3, 3) = px;
    } else if (haveShallow) {
        // Shallow 2:1 slope along bottom edge
        out.at(rot, 3, 0) = alphaBlend(out.at(rot, 3, 0), px, 1, 4);
        out.at(rot, 3, 1) = alphaBlend(out.at(rot, 3, 1), px, 3, 4);
        out.at(rot, 2, 2) = alphaBlend(out.at(rot, 2, 2), px, 1, 4);
        out.at(rot, 2, 3) = alphaBlend(out.at(rot, 2, 3), px, 3, 4);
        out.at(rot, 3, 2) = px;
        out.at(rot, 3, 3) = px;
    } else if (haveSteep) {
        // Steep 1:2 slope along right edge
        out.at(rot, 0, 3) = alphaBlend(out.at(rot, 0, 3), px, 1, 4);
        out.at(rot, 1, 3) = alphaBlend(out.at(rot, 1, 3), px, 3, 4);
        out.at(rot, 2, 2) = alphaBlend(out.at(rot, 2, 2), px, 1, 4);
        out.at(rot, 3, 2) = alphaBlend(out.at(rot, 3, 2), px, 3, 4);
        out.at(rot, 2, 3) = px;
        out.at(rot, 3, 3) = px;
    } else {
        // Classic crisp 45-degree diagonal
        out.at(rot, 3, 3) = px;
        out.at(rot, 2, 3) = alphaBlend(out.at(rot, 2, 3), px, 3, 4);
        out.at(rot, 3, 2) = alphaBlend(out.at(rot, 3, 2), px, 3, 4);
        out.at(rot, 2, 2) = alphaBlend(out.at(rot, 2, 2), px, 1, 4);
        out.at(rot, 1, 3) = alphaBlend(out.at(rot, 1, 3), px, 1, 8);
        out.at(rot, 3, 1) = alphaBlend(out.at(rot, 3, 1), px, 1, 8);
    }
    (void)A; (void)B1; (void)C1; (void)D0; (void)G0;
}

// Check if a sub-image is predominantly soft semi-transparent glow (like e.png specular highlight)
static bool isSoftAlphaGlow(const QImage &img) {
    int semi = 0, opaque = 0;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb *row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            int a = qAlpha(row[x]);
            if (a > 12 && a < 245) semi++;
            else if (a >= 245) opaque++;
        }
    }
    return semi > 40 && semi > opaque * 2;
}

// Upscale one isolated sprite/tile 4x using xBRZ-4x + subtle gradient smoothing
static QImage upscale4x(const QImage &srcIn) {
    QImage src = srcIn.convertToFormat(QImage::Format_ARGB32);
    int w = src.width(), h = src.height();
    if (w <= 0 || h <= 0) return QImage();

    // Soft translucent glow textures (like ball specular highlight e.png) look purest with
    // premultiplied bicubic/smooth scaling rather than cartoon edge stepping!
    if (isSoftAlphaGlow(src)) {
        QImage pm = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QImage up = pm.scaled(w * 4, h * 4, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        return up.convertToFormat(QImage::Format_ARGB32);
    }

    // Check if border has transparency -> pad outside with transparent; else clamp-to-edge (seamless tiles!)
    bool hasTransBorder = false;
    for (int x = 0; x < w && !hasTransBorder; ++x) {
        if (qAlpha(src.pixel(x, 0)) < 250 || qAlpha(src.pixel(x, h - 1)) < 250) hasTransBorder = true;
    }
    for (int y = 0; y < h && !hasTransBorder; ++y) {
        if (qAlpha(src.pixel(0, y)) < 250 || qAlpha(src.pixel(w - 1, y)) < 250) hasTransBorder = true;
    }

    auto sample = [&](int x, int y) -> RGBA {
        if (x < 0 || y < 0 || x >= w || y >= h) {
            if (hasTransBorder) return {0, 0, 0, 0};
            x = std::clamp(x, 0, w - 1);
            y = std::clamp(y, 0, h - 1);
        }
        return fromQRgb(src.pixel(x, y));
    };

    // 1. Run xBRZ-4x edge-directed pass
    QImage xbr(w * 4, h * 4, QImage::Format_ARGB32);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            // 5x5 neighborhood
            RGBA B1 = sample(x, y - 2), C1 = sample(x + 1, y - 2), A1 = sample(x - 1, y - 2);
            RGBA A0 = sample(x - 2, y - 1), A = sample(x - 1, y - 1), B = sample(x, y - 1), C = sample(x + 1, y - 1), C4 = sample(x + 2, y - 1);
            RGBA D0 = sample(x - 2, y),     D = sample(x - 1, y),     E = sample(x, y),     F = sample(x + 1, y),     F4 = sample(x + 2, y);
            RGBA G0 = sample(x - 2, y + 1), G = sample(x - 1, y + 1), H = sample(x, y + 1), I = sample(x + 1, y + 1), I4 = sample(x + 2, y + 1);
            RGBA G5 = sample(x - 1, y + 2), H5 = sample(x, y + 2),    I5 = sample(x + 1, y + 2);

            OutBlock4x4 blk;
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    blk.p[r][c] = E;

            // Blend all 4 corners symmetrically (0=BR, 1=TR, 2=TL, 3=BL)
            blendCorner4x(blk, 0, A, B, C, D, E, F, G, H, I, F4, I4, H5, I5, B1, C1, D0, G0);
            blendCorner4x(blk, 1, G, D, A, H, E, B, I, F, C, B1, C1, F4, C4, D0, A0, H5, I5);
            blendCorner4x(blk, 2, I, H, G, F, E, D, C, B, A, D0, A0, B1, A1, H5, G5, F4, C4);
            blendCorner4x(blk, 3, C, F, I, B, E, H, A, D, G, H5, G5, D0, G0, F4, I4, B1, A1);

            for (int r = 0; r < 4; ++r) {
                QRgb *dstRow = reinterpret_cast<QRgb*>(xbr.scanLine(y * 4 + r));
                for (int c = 0; c < 4; ++c) {
                    dstRow[x * 4 + c] = toQRgb(blk.p[r][c]);
                }
            }
        }
    }

    // 2. Hybrid smooth-gradient refinement:
    // Where local contrast is subtle (interior shading gradients, e.g. leather texture or curved ball shading),
    // blend softly with premultiplied smooth bilinear/bicubic upscaling so gradients have zero 4x4 block banding,
    // while keeping strong cartoon outlines & cutout alpha edges 100% crisp from xBRZ!
    QImage pmSrc = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage smooth = pmSrc.scaled(w * 4, h * 4, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .convertToFormat(QImage::Format_ARGB32);

    QImage out(w * 4, h * 4, QImage::Format_ARGB32);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            RGBA E = sample(x, y);
            double maxEdge = 0.0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    maxEdge = std::max(maxEdge, colorDist(E, sample(x + dx, y + dy)));
                }
            }
            // Low contrast (< 26) -> smooth shading (65% smooth, 35% xBR)
            // High contrast (> 65) -> pure crisp xBRZ (100% xBR)
            double t = std::clamp((maxEdge - 22.0) / 42.0, 0.0, 1.0);
            double smoothWeight = (1.0 - t) * 0.65;

            for (int r = 0; r < 4; ++r) {
                int oy = y * 4 + r;
                const QRgb *xRow = reinterpret_cast<const QRgb*>(xbr.constScanLine(oy));
                const QRgb *sRow = reinterpret_cast<const QRgb*>(smooth.constScanLine(oy));
                QRgb *oRow = reinterpret_cast<QRgb*>(out.scanLine(oy));
                for (int c = 0; c < 4; ++c) {
                    int ox = x * 4 + c;
                    if (smoothWeight <= 0.01) {
                        oRow[ox] = xRow[ox];
                    } else {
                        RGBA xc = fromQRgb(xRow[ox]);
                        RGBA sc = fromQRgb(sRow[ox]);
                        oRow[ox] = toQRgb(alphaBlend(xc, sc, int(std::lround(smoothWeight * 100.0)), 100));
                    }
                }
            }
        }
    }
    return out;
}

struct SubRect { int x, y, w, h; };

} // namespace

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: %s <raw_dir> <out_hd_dir> [rects.txt]\n", argv[0]);
        return 1;
    }
    QString rawDir = QString::fromUtf8(argv[1]);
    QString outDir = QString::fromUtf8(argv[2]);
    QDir().mkpath(outDir);

    // Optional per-file sub-sprite rects list (format: filename x y w h)
    std::map<std::string, std::vector<SubRect>> rectMap;
    if (argc >= 4) {
        QFile rf(QString::fromUtf8(argv[3]));
        if (rf.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QTextStream ts(&rf);
            while (!ts.atEnd()) {
                QString line = ts.readLine().trimmed();
                if (line.isEmpty() || line.startsWith('#')) continue;
                QStringList p = line.split(' ', Qt::SkipEmptyParts);
                if (p.size() == 5) {
                    rectMap[p[0].toStdString()].push_back({
                        p[1].toInt(), p[2].toInt(), p[3].toInt(), p[4].toInt()
                    });
                }
            }
        }
    }

    QDir dir(rawDir);
    QStringList pngs = dir.entryList(QStringList() << "*.png", QDir::Files, QDir::Name);
    int total = 0;
    for (const QString &name : pngs) {
        QImage src(dir.filePath(name));
        if (src.isNull()) continue;
        src = src.convertToFormat(QImage::Format_ARGB32);

        auto it = rectMap.find(name.toStdString());
        bool useSubRects = false;
        if (it != rectMap.end() && !it->second.empty()) {
            // Check no overlapping rects
            const auto &rs = it->second;
            bool overlap = false;
            for (size_t i = 0; i < rs.size() && !overlap; ++i) {
                for (size_t j = i + 1; j < rs.size(); ++j) {
                    if (rs[i].x < rs[j].x + rs[j].w && rs[j].x < rs[i].x + rs[i].w &&
                        rs[i].y < rs[j].y + rs[j].h && rs[j].y < rs[i].y + rs[i].h) {
                        overlap = true;
                        break;
                    }
                }
            }
            useSubRects = !overlap;
        }

        QImage dst;
        if (useSubRects) {
            // Start with whole-image 4x base (in case any unmapped border pixels exist), then cleanly overwrite every isolated sub-sprite!
            dst = upscale4x(src);
            for (const SubRect &r : it->second) {
                int rx = std::clamp(r.x, 0, src.width());
                int ry = std::clamp(r.y, 0, src.height());
                int rw = std::min(r.w, src.width() - rx);
                int rh = std::min(r.h, src.height() - ry);
                if (rw <= 0 || rh <= 0) continue;
                QImage sub = src.copy(rx, ry, rw, rh);
                QImage up = upscale4x(sub);
                for (int yy = 0; yy < up.height(); ++yy) {
                    const QRgb *sRow = reinterpret_cast<const QRgb*>(up.constScanLine(yy));
                    QRgb *dRow = reinterpret_cast<QRgb*>(dst.scanLine(ry * 4 + yy));
                    std::copy(sRow, sRow + up.width(), dRow + rx * 4);
                }
            }
        } else {
            dst = upscale4x(src);
        }

        QString outPath = QDir(outDir).filePath(name);
        dst.save(outPath, "PNG");
        total++;
    }
    std::printf("Upscaled %d PNGs to 4x HD in %s\n", total, outDir.toUtf8().constData());
    return 0;
}
