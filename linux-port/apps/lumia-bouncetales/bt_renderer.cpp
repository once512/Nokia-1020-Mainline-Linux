#include "bt_renderer.h"

#include <QPainter>
#include <cmath>
#include <cstdio>

namespace bt {

namespace {

constexpr const char *kColorVertSrc = R"(
attribute vec2 aPos;
attribute vec4 aCol;
uniform mat4 uMvp;
varying vec4 vCol;
void main() {
    gl_Position = uMvp * vec4(aPos, 0.0, 1.0);
    vCol = aCol;
}
)";

constexpr const char *kColorFragSrc = R"(
precision mediump float;
varying vec4 vCol;
void main() {
    gl_FragColor = vCol;
}
)";

constexpr const char *kTexVertSrc = R"(
attribute vec2 aPos;
attribute vec2 aUv;
attribute vec4 aCol;
uniform mat4 uMvp;
varying vec2 vUv;
varying vec4 vCol;
void main() {
    gl_Position = uMvp * vec4(aPos, 0.0, 1.0);
    vUv = aUv;
    vCol = aCol;
}
)";

// Exact original Bounce Tales Stolen-Color formula in GPU shader!
constexpr const char *kTexFragSrc = R"(
precision mediump float;
uniform sampler2D uTex;
uniform float uStolen;
varying vec2 vUv;
varying vec4 vCol;
void main() {
    vec4 c = texture2D(uTex, vUv);
    if (uStolen > 0.5) {
        vec3 sc = vec3((c.g + c.b) * 0.5, (c.b + c.r) * 0.5, (c.r + c.g) * 0.5);
        c.rgb = sc;
    }
    gl_FragColor = c * vCol;
}
)";

inline void unpackColor(uint32_t c, float alphaMul, float &r, float &g, float &b, float &a) {
    uint8_t aa = (c & 0xFF000000u) ? uint8_t((c >> 24) & 0xFF) : 255;
    r = float((c >> 16) & 0xFF) / 255.0f;
    g = float((c >> 8) & 0xFF) / 255.0f;
    b = float(c & 0xFF) / 255.0f;
    a = (float(aa) / 255.0f) * alphaMul;
}

} // namespace

HdRenderer::~HdRenderer() {
    shutdownGL();
}

bool HdRenderer::initGL(QOpenGLFunctions *gl, ResourceManager *res) {
    m_gl = gl;
    m_res = res;

    if (!m_colorProg.addShaderFromSourceCode(QOpenGLShader::Vertex, kColorVertSrc) ||
        !m_colorProg.addShaderFromSourceCode(QOpenGLShader::Fragment, kColorFragSrc)) {
        std::fprintf(stderr, "[BT] Color shader error: %s\n", m_colorProg.log().toUtf8().constData());
        return false;
    }
    m_colorProg.bindAttributeLocation("aPos", 0);
    m_colorProg.bindAttributeLocation("aCol", 1);
    if (!m_colorProg.link()) {
        std::fprintf(stderr, "[BT] Color shader link error: %s\n", m_colorProg.log().toUtf8().constData());
        return false;
    }
    m_colorMvpLoc = m_colorProg.uniformLocation("uMvp");

    if (!m_texProg.addShaderFromSourceCode(QOpenGLShader::Vertex, kTexVertSrc) ||
        !m_texProg.addShaderFromSourceCode(QOpenGLShader::Fragment, kTexFragSrc)) {
        std::fprintf(stderr, "[BT] Tex shader error: %s\n", m_texProg.log().toUtf8().constData());
        return false;
    }
    m_texProg.bindAttributeLocation("aPos", 0);
    m_texProg.bindAttributeLocation("aUv", 1);
    m_texProg.bindAttributeLocation("aCol", 2);
    if (!m_texProg.link()) {
        std::fprintf(stderr, "[BT] Tex shader link error: %s\n", m_texProg.log().toUtf8().constData());
        return false;
    }
    m_texMvpLoc = m_texProg.uniformLocation("uMvp");
    m_texSamplerLoc = m_texProg.uniformLocation("uTex");
    m_texStolenLoc = m_texProg.uniformLocation("uStolen");

    m_colorVerts.reserve(8192);
    m_texVerts.reserve(4096);
    return true;
}

void HdRenderer::shutdownGL() {
    if (!m_gl) return;
    for (int i = 0; i < ResourceManager::kNumImages; ++i) {
        if (m_atlasTex[i]) {
            m_gl->glDeleteTextures(1, &m_atlasTex[i]);
            m_atlasTex[i] = 0;
        }
    }
    for (auto &kv : m_textCache) {
        if (kv.second.tex) m_gl->glDeleteTextures(1, &kv.second.tex);
    }
    m_textCache.clear();
    m_textLru.clear();
    m_gl = nullptr;
}

void HdRenderer::beginFrame(int physW, int physH, bool rotate90CW) {
    m_physW = physW;
    m_physH = physH;
    m_rot90 = rotate90CW;

    // Build column-major MVP mapping logical [0..kLogicalW] x [0..kLogicalH] -> NDC [-1..1]^2
    // Normal landscape:
    //   ndc_x =  2*lx/W - 1
    //   ndc_y =  1 - 2*ly/H
    // 90-deg CW rotated on Lumia 1020 portrait display (physW=768, physH=1280):
    //   When user holds phone rotated 90-deg CW (top of phone on right, chin on left):
    //   logical +X (left->right) maps to physical +Y (top->bottom -> NDC Y from +1 to -1)
    //   logical +Y (top->bottom) maps to physical -X (right->left -> NDC X from +1 to -1)
    //   Verify against lumia-bounce (rotate(90), translate(0, -H)):
    //     px = (H - ly) * (physW / H)  -> ndc_x = 1 - 2*ly/H
    //     py = lx * (physH / W)        -> ndc_y = 1 - 2*lx/W
    std::memset(m_mvp, 0, sizeof(m_mvp));
    if (!m_rot90) {
        m_mvp[0]  =  2.0f / float(kLogicalW);
        m_mvp[5]  = -2.0f / float(kLogicalH);
        m_mvp[10] =  1.0f;
        m_mvp[12] = -1.0f;
        m_mvp[13] =  1.0f;
        m_mvp[15] =  1.0f;
    } else {
        m_mvp[1]  = -2.0f / float(kLogicalW); // ndc_y from lx
        m_mvp[4]  = -2.0f / float(kLogicalH); // ndc_x from ly
        m_mvp[10] =  1.0f;
        m_mvp[12] =  1.0f;
        m_mvp[13] =  1.0f;
        m_mvp[15] =  1.0f;
    }

    m_gl->glViewport(0, 0, m_physW, m_physH);
    m_gl->glDisable(GL_DEPTH_TEST);
    m_gl->glDisable(GL_CULL_FACE);
    m_gl->glEnable(GL_BLEND);
    m_gl->glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    m_gl->glEnable(GL_SCISSOR_TEST);
    resetClip();
    m_gl->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    m_gl->glClear(GL_COLOR_BUFFER_BIT);

    m_inTexMode = false;
    m_boundTex = 0;
    m_boundStolen = false;
    m_alphaOverride = 1.0f;
    m_nextTransform = -1;
}

void HdRenderer::endFrame() {
    flush();
    m_gl->glDisable(GL_SCISSOR_TEST);
}

void HdRenderer::flush() {
    flushColorBatch();
    flushTexBatch();
}

void HdRenderer::physToLogical(float px, float py, float &lx, float &ly) const {
    if (!m_rot90) {
        lx = px * float(kLogicalW) / float(std::max(1, m_physW));
        ly = py * float(kLogicalH) / float(std::max(1, m_physH));
    } else {
        // Inverse of px = (1 - ly/H)*physW, py = (lx/W)*physH
        lx = py * float(kLogicalW) / float(std::max(1, m_physH));
        ly = (1.0f - px / float(std::max(1, m_physW))) * float(kLogicalH);
    }
}

void HdRenderer::applyScissor() {
    if (!m_gl) return;
    int cx = std::clamp(m_clipX, 0, kLogicalW);
    int cy = std::clamp(m_clipY, 0, kLogicalH);
    int cw = std::clamp(m_clipW - (cx - m_clipX), 0, kLogicalW - cx);
    int ch = std::clamp(m_clipH - (cy - m_clipY), 0, kLogicalH - cy);

    if (!m_rot90) {
        int sx = int(std::floor(float(cx) * m_physW / kLogicalW));
        int sw = int(std::ceil(float(cw) * m_physW / kLogicalW));
        int syTop = int(std::floor(float(cy) * m_physH / kLogicalH));
        int sh = int(std::ceil(float(ch) * m_physH / kLogicalH));
        int sy = m_physH - (syTop + sh);
        m_gl->glScissor(std::max(0, sx), std::max(0, sy), std::max(0, sw), std::max(0, sh));
    } else {
        // Logical [cx..cx+cw] -> physical Y top-down [py0..py1] -> GL scissor bottom-up [physH-py1 .. physH-py0]
        // Logical [cy..cy+ch] -> physical X right-to-left: px0 = physW - (cy+ch)*physW/H, px1 = physW - cy*physW/H
        int sx = int(std::floor(float(kLogicalH - (cy + ch)) * m_physW / kLogicalH));
        int sw = int(std::ceil(float(ch) * m_physW / kLogicalH));
        int sy = int(std::floor(float(kLogicalW - (cx + cw)) * m_physH / kLogicalW));
        int sh = int(std::ceil(float(cw) * m_physH / kLogicalW));
        m_gl->glScissor(std::max(0, sx), std::max(0, sy), std::max(0, sw), std::max(0, sh));
    }
}

void HdRenderer::setClip(int x, int y, int w, int h) {
    if (x == m_clipX && y == m_clipY && w == m_clipW && h == m_clipH) return;
    flush();
    m_clipX = x; m_clipY = y; m_clipW = w; m_clipH = h;
    applyScissor();
}

void HdRenderer::resetClip() {
    flush();
    m_clipX = 0; m_clipY = 0; m_clipW = kLogicalW; m_clipH = kLogicalH;
    applyScissor();
}

bool HdRenderer::setChildClip(int x, int y, int w, int h, int oldClip[4]) {
    oldClip[0] = m_clipX; oldClip[1] = m_clipY; oldClip[2] = m_clipW; oldClip[3] = m_clipH;
    int nx = x, ny = y, nw = w, nh = h;
    if (nx < m_clipX) { nw -= (m_clipX - nx); nx = m_clipX; }
    if (ny < m_clipY) { nh -= (m_clipY - ny); ny = m_clipY; }
    if (nx + nw > m_clipX + m_clipW) nw = (m_clipX + m_clipW) - nx;
    if (ny + nh > m_clipY + m_clipH) nh = (m_clipY + m_clipH) - ny;
    if (nw <= 0 || nh <= 0) return false;
    setClip(nx, ny, nw, nh);
    return true;
}

void HdRenderer::setColor(uint32_t rgbOrArgb) {
    m_curColor = rgbOrArgb;
}

void HdRenderer::ensureColorMode() {
    if (m_inTexMode) {
        flushTexBatch();
        m_inTexMode = false;
    }
}

void HdRenderer::ensureTexMode(GLuint tex, bool stolen) {
    if (!m_inTexMode) {
        flushColorBatch();
        m_inTexMode = true;
        m_boundTex = tex;
        m_boundStolen = stolen;
    } else if (m_boundTex != tex || m_boundStolen != stolen) {
        flushTexBatch();
        m_boundTex = tex;
        m_boundStolen = stolen;
    }
}

void HdRenderer::flushColorBatch() {
    if (m_colorVerts.empty()) return;
    m_colorProg.bind();
    m_gl->glUniformMatrix4fv(m_colorMvpLoc, 1, GL_FALSE, m_mvp);
    m_gl->glEnableVertexAttribArray(0);
    m_gl->glEnableVertexAttribArray(1);
    m_gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(ColorVert), &m_colorVerts[0].x);
    m_gl->glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(ColorVert), &m_colorVerts[0].r);
    m_gl->glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_colorVerts.size()));
    m_gl->glDisableVertexAttribArray(1);
    m_gl->glDisableVertexAttribArray(0);
    m_colorVerts.clear();
}

void HdRenderer::flushTexBatch() {
    if (m_texVerts.empty()) return;
    m_texProg.bind();
    m_gl->glUniformMatrix4fv(m_texMvpLoc, 1, GL_FALSE, m_mvp);
    m_gl->glActiveTexture(GL_TEXTURE0);
    m_gl->glBindTexture(GL_TEXTURE_2D, m_boundTex);
    m_gl->glUniform1i(m_texSamplerLoc, 0);
    m_gl->glUniform1f(m_texStolenLoc, m_boundStolen ? 1.0f : 0.0f);
    m_gl->glEnableVertexAttribArray(0);
    m_gl->glEnableVertexAttribArray(1);
    m_gl->glEnableVertexAttribArray(2);
    m_gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(TexVert), &m_texVerts[0].x);
    m_gl->glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(TexVert), &m_texVerts[0].u);
    m_gl->glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(TexVert), &m_texVerts[0].r);
    m_gl->glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(m_texVerts.size()));
    m_gl->glDisableVertexAttribArray(2);
    m_gl->glDisableVertexAttribArray(1);
    m_gl->glDisableVertexAttribArray(0);
    m_texVerts.clear();
}

void HdRenderer::pushQuadColor(float x, float y, float w, float h, float r, float g, float b, float a) {
    ensureColorMode();
    float x2 = x + w, y2 = y + h;
    m_colorVerts.push_back({x,  y,  r, g, b, a});
    m_colorVerts.push_back({x2, y,  r, g, b, a});
    m_colorVerts.push_back({x2, y2, r, g, b, a});
    m_colorVerts.push_back({x,  y,  r, g, b, a});
    m_colorVerts.push_back({x2, y2, r, g, b, a});
    m_colorVerts.push_back({x,  y2, r, g, b, a});
}

void HdRenderer::fillRect(float x, float y, float w, float h) {
    if (w <= 0 || h <= 0) return;
    float r, g, b, a;
    unpackColor(m_curColor, m_alphaOverride, r, g, b, a);
    pushQuadColor(x, y, w, h, r, g, b, a);
}

void HdRenderer::fillRectColor(float x, float y, float w, float h, uint32_t argb) {
    if (w <= 0 || h <= 0) return;
    float r, g, b, a;
    unpackColor(argb, m_alphaOverride, r, g, b, a);
    pushQuadColor(x, y, w, h, r, g, b, a);
}

void HdRenderer::fillGradientRect(float x, float y, float w, float h, uint32_t topRgb, uint32_t botRgb) {
    ensureColorMode();
    float r1, g1, b1, a1, r2, g2, b2, a2;
    unpackColor(topRgb | 0xFF000000u, m_alphaOverride, r1, g1, b1, a1);
    unpackColor(botRgb | 0xFF000000u, m_alphaOverride, r2, g2, b2, a2);
    float x2 = x + w, y2 = y + h;
    m_colorVerts.push_back({x,  y,  r1, g1, b1, a1});
    m_colorVerts.push_back({x2, y,  r1, g1, b1, a1});
    m_colorVerts.push_back({x2, y2, r2, g2, b2, a2});
    m_colorVerts.push_back({x,  y,  r1, g1, b1, a1});
    m_colorVerts.push_back({x2, y2, r2, g2, b2, a2});
    m_colorVerts.push_back({x,  y2, r2, g2, b2, a2});
}

void HdRenderer::drawRect(float x, float y, float w, float h, float t) {
    fillRect(x, y, w + t, t);
    fillRect(x, y + h, w + t, t);
    fillRect(x, y, t, h + t);
    fillRect(x + w, y, t, h + t);
}

void HdRenderer::fillTriangle(float x1, float y1, float x2, float y2, float x3, float y3) {
    ensureColorMode();
    float r, g, b, a;
    unpackColor(m_curColor, m_alphaOverride, r, g, b, a);
    m_colorVerts.push_back({x1, y1, r, g, b, a});
    m_colorVerts.push_back({x2, y2, r, g, b, a});
    m_colorVerts.push_back({x3, y3, r, g, b, a});
}

void HdRenderer::fillPolygon(const float *xs, const float *ys, int count, uint32_t argb) {
    if (count < 3) return;
    ensureColorMode();
    float r, g, b, a;
    unpackColor(argb, m_alphaOverride, r, g, b, a);
    // WaterObject polygons are vertical strips above seafloor (points 0=(maxx,maxy), 1=(minx,maxy), 2..N-1=surface)!
    // Standard triangle fan from vertex 0 works cleanly for convex quads AND seafloor-to-wave strips when seafloor is flat!
    // Even better: for water wave polygons where point 0=(maxx,maxy), 1=(minx,maxy), 2..N-1=(surface left->right),
    // decompose into vertical trapezoid strips (zero concave artifacts even with steep waves!).
    if (count > 4 && std::abs(ys[0] - ys[1]) < 1.5f && xs[0] > xs[1]) {
        float floorY = ys[0];
        for (int i = 2; i < count - 1; ++i) {
            float x0 = xs[i],     y0 = ys[i];
            float x1 = xs[i + 1], y1 = ys[i + 1];
            m_colorVerts.push_back({x0, floorY, r, g, b, a});
            m_colorVerts.push_back({x0, y0,     r, g, b, a});
            m_colorVerts.push_back({x1, y1,     r, g, b, a});
            m_colorVerts.push_back({x0, floorY, r, g, b, a});
            m_colorVerts.push_back({x1, y1,     r, g, b, a});
            m_colorVerts.push_back({x1, floorY, r, g, b, a});
        }
        return;
    }
    for (int i = 1; i < count - 1; ++i) {
        m_colorVerts.push_back({xs[0],     ys[0],     r, g, b, a});
        m_colorVerts.push_back({xs[i],     ys[i],     r, g, b, a});
        m_colorVerts.push_back({xs[i + 1], ys[i + 1], r, g, b, a});
    }
}

void HdRenderer::fillArc(float x, float y, float w, float h, float startDeg, float sweepDeg) {
    if (w <= 0.0f || h <= 0.0f || std::abs(sweepDeg) < 0.01f) return;
    ensureColorMode();
    float r, g, b, a;
    unpackColor(m_curColor, m_alphaOverride, r, g, b, a);
    float cx = x + w * 0.5f;
    float cy = y + h * 0.5f;
    float rx = w * 0.5f;
    float ry = h * 0.5f;
    // High segment count so Bounce's squash-and-stretch body & Wolly beach ball are razor-smooth HD vectors!
    int segs = std::max(10, int(std::ceil(std::abs(sweepDeg) / 7.5f)));
    constexpr float kDeg2Rad = 3.1415926535f / 180.0f;
    // Note: J2ME Graphics.fillArc has 0 deg = 3 o'clock, counter-clockwise positive (so Y = cy - ry*sin(rad))
    for (int i = 0; i < segs; ++i) {
        float a0 = (startDeg + sweepDeg * float(i) / float(segs)) * kDeg2Rad;
        float a1 = (startDeg + sweepDeg * float(i + 1) / float(segs)) * kDeg2Rad;
        m_colorVerts.push_back({cx, cy, r, g, b, a});
        m_colorVerts.push_back({cx + rx * std::cos(a0), cy - ry * std::sin(a0), r, g, b, a});
        m_colorVerts.push_back({cx + rx * std::cos(a1), cy - ry * std::sin(a1), r, g, b, a});
    }
}

void HdRenderer::fillCircle(float cx, float cy, float rad, uint32_t argb) {
    uint32_t saved = m_curColor;
    m_curColor = argb;
    fillArc(cx - rad, cy - rad, rad * 2.0f, rad * 2.0f, 0.0f, 360.0f);
    m_curColor = saved;
}

void HdRenderer::drawCircleOutline(float cx, float cy, float rad, float thickness, uint32_t argb) {
    ensureColorMode();
    float r, g, b, a;
    unpackColor(argb, m_alphaOverride, r, g, b, a);
    float rIn = std::max(0.0f, rad - thickness * 0.5f);
    float rOut = rad + thickness * 0.5f;
    constexpr int segs = 40;
    constexpr float kTwoPi = 6.2831853f;
    for (int i = 0; i < segs; ++i) {
        float a0 = kTwoPi * float(i) / segs;
        float a1 = kTwoPi * float(i + 1) / segs;
        float c0 = std::cos(a0), s0 = std::sin(a0);
        float c1 = std::cos(a1), s1 = std::sin(a1);
        float ix0 = cx + rIn * c0,  iy0 = cy + rIn * s0;
        float ox0 = cx + rOut * c0, oy0 = cy + rOut * s0;
        float ix1 = cx + rIn * c1,  iy1 = cy + rIn * s1;
        float ox1 = cx + rOut * c1, oy1 = cy + rOut * s1;
        m_colorVerts.push_back({ix0, iy0, r, g, b, a});
        m_colorVerts.push_back({ox0, oy0, r, g, b, a});
        m_colorVerts.push_back({ox1, oy1, r, g, b, a});
        m_colorVerts.push_back({ix0, iy0, r, g, b, a});
        m_colorVerts.push_back({ox1, oy1, r, g, b, a});
        m_colorVerts.push_back({ix1, iy1, r, g, b, a});
    }
}

GLuint HdRenderer::ensureAtlasTexture(int imageId, int *texW, int *texH, int *scale) {
    if (imageId < 0 || imageId >= ResourceManager::kNumImages) return 0;
    if (!m_atlasTex[imageId]) {
        int sc = 1;
        const QImage *img = m_res ? m_res->getAtlasImage(imageId, &sc) : nullptr;
        if (!img || img->isNull()) return 0;
        GLuint tid = 0;
        m_gl->glGenTextures(1, &tid);
        m_gl->glBindTexture(GL_TEXTURE_2D, tid);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        m_gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        m_gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img->width(), img->height(), 0,
                           GL_RGBA, GL_UNSIGNED_BYTE, img->constBits());
        m_atlasTex[imageId] = tid;
        m_atlasW[imageId] = img->width();
        m_atlasH[imageId] = img->height();
        m_atlasScale[imageId] = sc;
    }
    if (texW) *texW = m_atlasW[imageId];
    if (texH) *texH = m_atlasH[imageId];
    if (scale) *scale = m_atlasScale[imageId];
    return m_atlasTex[imageId];
}

void HdRenderer::drawImageRes(float xpos, float ypos, int mapId, bool applyStolenColor) {
    if (!m_res || mapId < 0) return;
    int xform = m_nextTransform;
    m_nextTransform = -1;

    m_leafScratch.clear();
    m_res->collectDrawLeaves(0, 0, mapId, m_leafScratch);

    for (const auto &leaf : m_leafScratch) {
        int tw = 0, th = 0, sc = 1;
        GLuint tid = ensureAtlasTexture(leaf.imageId, &tw, &th, &sc);
        if (!tid || tw <= 0 || th <= 0) continue;

        ensureTexMode(tid, applyStolenColor && m_stolenColor);

        // Inset UVs by 0.25 HD pixel (0.06 logical px) to guarantee zero edge bleeding under GL_LINEAR!
        float u0 = (float(leaf.atlasX * sc) + 0.35f) / float(tw);
        float v0 = (float(leaf.atlasY * sc) + 0.35f) / float(th);
        float u1 = (float((leaf.atlasX + leaf.width) * sc) - 0.35f) / float(tw);
        float v1 = (float((leaf.atlasY + leaf.height) * sc) - 0.35f) / float(th);

        float x0 = xpos + float(leaf.drawX);
        float y0 = ypos + float(leaf.drawY);
        float w = float(leaf.width);
        float h = float(leaf.height);
        if (xform == Gfx::TRANS_ROT90 || xform == Gfx::TRANS_ROT270 ||
            xform == Gfx::TRANS_MIRROR_ROT90 || xform == Gfx::TRANS_MIRROR_ROT270) {
            std::swap(w, h);
        }
        float x1 = x0 + w;
        float y1 = y0 + h;

        // 4 corner UVs: TL, TR, BR, BL
        float uv[4][2] = { {u0, v0}, {u1, v0}, {u1, v1}, {u0, v1} };
        if (xform == Gfx::TRANS_MIRROR) {
            float tmp[4][2] = { {u1, v0}, {u0, v0}, {u0, v1}, {u1, v1} };
            std::memcpy(uv, tmp, sizeof(uv));
        } else if (xform == Gfx::TRANS_ROT180) {
            float tmp[4][2] = { {u1, v1}, {u0, v1}, {u0, v0}, {u1, v0} };
            std::memcpy(uv, tmp, sizeof(uv));
        } else if (xform == Gfx::TRANS_ROT90) {
            float tmp[4][2] = { {u0, v1}, {u0, v0}, {u1, v0}, {u1, v1} };
            std::memcpy(uv, tmp, sizeof(uv));
        } else if (xform == Gfx::TRANS_ROT270) {
            float tmp[4][2] = { {u1, v0}, {u1, v1}, {u0, v1}, {u0, v0} };
            std::memcpy(uv, tmp, sizeof(uv));
        } else if (xform == Gfx::TRANS_MIRROR_ROT180) {
            float tmp[4][2] = { {u0, v1}, {u1, v1}, {u1, v0}, {u0, v0} };
            std::memcpy(uv, tmp, sizeof(uv));
        }

        float a = m_alphaOverride;
        m_texVerts.push_back({x0, y0, uv[0][0], uv[0][1], 1, 1, 1, a});
        m_texVerts.push_back({x1, y0, uv[1][0], uv[1][1], 1, 1, 1, a});
        m_texVerts.push_back({x1, y1, uv[2][0], uv[2][1], 1, 1, 1, a});
        m_texVerts.push_back({x0, y0, uv[0][0], uv[0][1], 1, 1, 1, a});
        m_texVerts.push_back({x1, y1, uv[2][0], uv[2][1], 1, 1, 1, a});
        m_texVerts.push_back({x0, y1, uv[3][0], uv[3][1], 1, 1, 1, a});
    }
}

void HdRenderer::drawImageResAnchored(float x, float y, int mapId, int anchor, bool applyStolenColor) {
    if (!m_res || mapId < 0) return;
    int w = m_res->getImageMapParam(mapId, ImageMapParam::WIDTH);
    int h = m_res->getImageMapParam(mapId, ImageMapParam::HEIGHT);
    int ox = m_res->getImageMapParam(mapId, ImageMapParam::ORIGIN_X);
    int oy = m_res->getImageMapParam(mapId, ImageMapParam::ORIGIN_Y);
    if (m_nextTransform == Gfx::TRANS_ROT90 || m_nextTransform == Gfx::TRANS_ROT270) {
        std::swap(w, h);
    }
    float ax = x + float(ox);
    float ay = y + float(oy);
    if (anchor & Gfx::HCENTER) ax -= float(w) * 0.5f;
    if (anchor & Gfx::RIGHT)   ax -= float(w);
    if (anchor & Gfx::VCENTER) ay -= float(h) * 0.5f;
    if (anchor & Gfx::BOTTOM)  ay -= float(h);
    drawImageRes(ax, ay, mapId, applyStolenColor);
}

void HdRenderer::drawImageResTransformed(float x, float y, int mapId, int anchor, int transform) {
    m_nextTransform = transform;
    drawImageResAnchored(x, y, mapId, anchor, false);
}

void HdRenderer::drawAnimatedImageRes(float xpos, float ypos, int imageId, int frame, bool applyStolenColor) {
    if (!m_res) return;
    int realId = m_res->getImageIdAfterAnimation(imageId, frame);
    if (realId >= 0) {
        drawImageRes(xpos, ypos, realId, applyStolenColor);
    }
}

QFont HdRenderer::makeQtFont(int fontId, float pixelScale) const {
    QFont f("Noto Sans CJK SC");
    // Logical J2ME S40 font sizes (~11px / 13px / 11px) scaled smoothly to HD pixels (e.g. 2.4x -> 26..32px!)
    float logPx = 11.5f;
    if (fontId == -1) { // italic story text
        logPx = 11.5f;
        f.setItalic(true);
    } else if (fontId == -2) { // bold titles & main menu
        logPx = 13.5f;
        f.setBold(true);
    } else { // -3 normal UI text
        logPx = 11.5f;
        f.setBold(false);
    }
    f.setPixelSize(std::max(10, int(std::lround(logPx * pixelScale))));
    return f;
}

int HdRenderer::getFontHeight(int fontId) const {
    if (fontId == -2) return 17;
    if (fontId == -1) return 15;
    return 15;
}

int HdRenderer::getStrRenderWidth(int fontId, const QString &str) const {
    if (str.isEmpty()) return 0;
    // Measure at 2.4x HD then convert back to logical units for crisp wrapping accuracy!
    QFont f = makeQtFont(fontId, 2.4f);
    QFontMetrics fm(f);
    return int(std::ceil(float(fm.horizontalAdvance(str)) / 2.4f));
}

void HdRenderer::setTextStyle(int fontId, int shadowType) {
    m_curFont = fontId;
    m_shadowType = shadowType;
    m_textColors[0] = 0xFF000000u;
}

void HdRenderer::setTextColor(int slot, uint32_t rgb) {
    if (slot == 0 || slot == 1) {
        m_textColors[slot] = 0xFF000000u | (rgb & 0x00FFFFFFu);
    }
}

void HdRenderer::drawText(const QString &str, float xpos, float ypos, int anchor) {
    if (str.isEmpty() || !m_gl) return;
    constexpr float kTexScale = 2.4f;

    TextCacheKey key{ str, m_curFont, m_shadowType, m_textColors[0], m_textColors[1] };
    auto it = m_textCache.find(key);
    TextEntry entry;
    if (it != m_textCache.end()) {
        entry = it->second;
    } else {
        // Evict oldest if cache > 240 entries
        while (m_textCache.size() >= 240 && !m_textLru.empty()) {
            const TextCacheKey &oldK = m_textLru.front();
            auto oit = m_textCache.find(oldK);
            if (oit != m_textCache.end()) {
                if (oit->second.tex) m_gl->glDeleteTextures(1, &oit->second.tex);
                m_textCache.erase(oit);
            }
            m_textLru.pop_front();
        }

        QFont f = makeQtFont(m_curFont, kTexScale);
        QFontMetrics fm(f);
        int pad = 4;
        int pw = std::max(4, fm.horizontalAdvance(str) + pad * 2 + 4);
        int ph = std::max(4, fm.height() + pad * 2 + 4);
        QImage img(pw, ph, QImage::Format_RGBA8888);
        img.fill(Qt::transparent);

        QPainter p(&img);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setFont(f);
        int baseX = pad + 1;
        int baseY = pad + fm.ascent() + 1;

        QColor fg((m_textColors[0] >> 16) & 0xFF, (m_textColors[0] >> 8) & 0xFF, m_textColors[0] & 0xFF);
        QColor sh((m_textColors[1] >> 16) & 0xFF, (m_textColors[1] >> 8) & 0xFF, m_textColors[1] & 0xFF);

        if (m_shadowType == 2) {
            p.setPen(sh);
            p.drawText(baseX + 2, baseY + 2, str);
        } else if (m_shadowType == 3) {
            // Crisp 8-direction HD storybook outline!
            p.setPen(sh);
            for (int dy = -2; dy <= 2; dy += 2) {
                for (int dx = -2; dx <= 2; dx += 2) {
                    if (dx != 0 || dy != 0) p.drawText(baseX + dx, baseY + dy, str);
                }
            }
        }
        p.setPen(fg);
        p.drawText(baseX, baseY, str);
        p.end();

        GLuint tid = 0;
        m_gl->glGenTextures(1, &tid);
        m_gl->glBindTexture(GL_TEXTURE_2D, tid);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        m_gl->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        m_gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.width(), img.height(), 0,
                           GL_RGBA, GL_UNSIGNED_BYTE, img.constBits());

        entry.tex = tid;
        entry.logW = int(std::ceil(float(pw) / kTexScale));
        entry.logH = int(std::ceil(float(ph) / kTexScale));
        entry.pad = int(std::round(float(pad + 1) / kTexScale));
        m_textCache.emplace(key, entry);
        m_textLru.push_back(key);
    }

    float textW = float(entry.logW - entry.pad * 2);
    float textH = float(getFontHeight(m_curFont));
    float dx = xpos;
    float dy = ypos;
    if (anchor & Gfx::HCENTER) dx -= textW * 0.5f;
    if (anchor & Gfx::RIGHT)   dx -= textW;
    if (anchor & Gfx::VCENTER) dy -= textH * 0.5f;
    if (anchor & Gfx::BOTTOM)  dy -= textH;

    float x0 = dx - float(entry.pad);
    float y0 = dy - float(entry.pad);
    float x1 = x0 + float(entry.logW);
    float y1 = y0 + float(entry.logH);

    ensureTexMode(entry.tex, false);
    float a = m_alphaOverride;
    m_texVerts.push_back({x0, y0, 0.0f, 0.0f, 1, 1, 1, a});
    m_texVerts.push_back({x1, y0, 1.0f, 0.0f, 1, 1, 1, a});
    m_texVerts.push_back({x1, y1, 1.0f, 1.0f, 1, 1, 1, a});
    m_texVerts.push_back({x0, y0, 0.0f, 0.0f, 1, 1, 1, a});
    m_texVerts.push_back({x1, y1, 1.0f, 1.0f, 1, 1, 1, a});
    m_texVerts.push_back({x0, y1, 0.0f, 1.0f, 1, 1, 1, a});
}

} // namespace bt
