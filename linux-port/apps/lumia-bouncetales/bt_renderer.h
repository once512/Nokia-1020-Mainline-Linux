#pragma once
// Hardware OpenGL ES 2.0 HD Renderer for Nokia Bounce Tales on Lumia 1020 (Adreno 225 FD220)
// Renders:
//   - Vector GeometryObject triangle meshes & WaterObject waves at native 1280x768 floating-point HD
//   - 4x xBRZ HD upscaled sprite & classic Nokia UI atlases with GL_LINEAR supersampling
//   - Smooth GPU sky gradients & GPU stolen-color desaturation shader
//   - Native HD anti-aliased Qt6 Noto Sans CJK / cartoon fonts (cached GLES2 textures)
//   - Seamless 90-deg CW portrait->landscape hardware transform for Lumia 1020 (768x1280 -> 1280x768)

#include "bt_resources.h"
#include "bt_types.h"

#include <QFont>
#include <QFontMetrics>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QString>
#include <cstdint>
#include <list>
#include <unordered_map>
#include <vector>

namespace bt {

struct TextCacheKey {
    QString text;
    int fontId;
    int shadowType;
    uint32_t fgColor;
    uint32_t shColor;
    bool operator==(const TextCacheKey &o) const {
        return fontId == o.fontId && shadowType == o.shadowType &&
               fgColor == o.fgColor && shColor == o.shColor && text == o.text;
    }
};

struct TextCacheKeyHash {
    size_t operator()(const TextCacheKey &k) const {
        size_t h = qHash(k.text);
        h ^= size_t(k.fontId) * 2654435761u;
        h ^= size_t(k.shadowType) * 40503u;
        h ^= size_t(k.fgColor) * 2246822519u;
        h ^= size_t(k.shColor) * 3266489917u;
        return h;
    }
};

class HdRenderer {
public:
    // Logical canvas dimensions: 533x320 @ 2.4x HD = 1280x768 (100% height match to 240x320, 2.22x widescreen!)
    static constexpr int kLogicalW = 533;
    static constexpr int kLogicalH = 320;

    HdRenderer() = default;
    ~HdRenderer();

    bool initGL(QOpenGLFunctions *gl, ResourceManager *res);
    void shutdownGL();

    void beginFrame(int physW, int physH, bool rotate90CW);
    void endFrame();
    void flush();

    // Clip rectangle in logical coordinates (mapped to hardware glScissor!)
    void setClip(int x, int y, int w, int h);
    void resetClip();
    int clipX() const { return m_clipX; }
    int clipY() const { return m_clipY; }
    int clipW() const { return m_clipW; }
    int clipH() const { return m_clipH; }
    bool setChildClip(int x, int y, int w, int h, int oldClip[4]);

    // Color & state
    void setColor(uint32_t rgbOrArgb);
    void setAlphaOverride(float alpha) { m_alphaOverride = alpha; } // 1.0 = normal, <1.0 = fade!
    void setStolenColorMode(bool stolen) { m_stolenColor = stolen; }
    bool stolenColorMode() const { return m_stolenColor; }

    // Vector primitives (all in floating-point logical coordinates -> crisp native 1280x768!)
    void fillRect(float x, float y, float w, float h);
    void fillRectColor(float x, float y, float w, float h, uint32_t argb);
    void fillGradientRect(float x, float y, float w, float h, uint32_t topRgb, uint32_t botRgb);
    void drawRect(float x, float y, float w, float h, float thickness = 1.0f);
    void fillTriangle(float x1, float y1, float x2, float y2, float x3, float y3);
    void fillPolygon(const float *xs, const float *ys, int count, uint32_t argb);
    void fillArc(float x, float y, float w, float h, float startDeg, float sweepDeg);
    void fillCircle(float cx, float cy, float r, uint32_t argb);
    void drawCircleOutline(float cx, float cy, float r, float thickness, uint32_t argb);

    // 4x HD Sprite drawing (exact 1:1 API with GameRuntime.java)
    void drawImageRes(float xpos, float ypos, int mapId, bool applyStolenColor = false);
    void drawImageResAnchored(float x, float y, int mapId, int anchor, bool applyStolenColor = false);
    void drawImageResTransformed(float x, float y, int mapId, int anchor, int transform);
    void drawAnimatedImageRes(float xpos, float ypos, int imageId, int frame, bool applyStolenColor = false);

    // HD Anti-Aliased Fonts (replacing J2ME bitmap text while matching logical metrics!)
    int getFontHeight(int fontId) const;
    int getStrRenderWidth(int fontId, const QString &str) const;
    void setTextStyle(int fontId, int shadowType);
    void setTextColor(int slot, uint32_t rgb);
    void drawText(const QString &str, float xpos, float ypos, int anchor);
    int currentFont() const { return m_curFont; }

    // Map physical touch point (px, py) to logical coordinates (lx, ly)
    void physToLogical(float px, float py, float &lx, float &ly) const;

    // Upload/rebind texture for a given atlas ID (0..45)
    GLuint ensureAtlasTexture(int imageId, int *texW = nullptr, int *texH = nullptr, int *scale = nullptr);

private:
    struct ColorVert { float x, y, r, g, b, a; };
    struct TexVert   { float x, y, u, v, r, g, b, a; };

    struct TextEntry {
        GLuint tex = 0;
        int logW = 0;
        int logH = 0;
        int pad = 0;
    };

    void ensureColorMode();
    void ensureTexMode(GLuint tex, bool stolen);
    void flushColorBatch();
    void flushTexBatch();
    void pushQuadColor(float x, float y, float w, float h, float r, float g, float b, float a);
    void applyScissor();
    QFont makeQtFont(int fontId, float pixelScale) const;

    QOpenGLFunctions *m_gl = nullptr;
    ResourceManager *m_res = nullptr;
    QOpenGLShaderProgram m_colorProg;
    QOpenGLShaderProgram m_texProg;
    int m_colorMvpLoc = -1;
    int m_texMvpLoc = -1;
    int m_texSamplerLoc = -1;
    int m_texStolenLoc = -1;

    int m_physW = 1280;
    int m_physH = 768;
    bool m_rot90 = false;
    float m_mvp[16] = {};

    int m_clipX = 0, m_clipY = 0, m_clipW = kLogicalW, m_clipH = kLogicalH;

    uint32_t m_curColor = 0xFFFFFFFFu;
    float m_alphaOverride = 1.0f;
    bool m_stolenColor = false;
    int m_nextTransform = -1;

    int m_curFont = -3;
    int m_shadowType = 1;
    uint32_t m_textColors[2] = { 0xFFFFFFFFu, 0xFF000000u };

    // Batches
    bool m_inTexMode = false;
    GLuint m_boundTex = 0;
    bool m_boundStolen = false;
    std::vector<ColorVert> m_colorVerts;
    std::vector<TexVert> m_texVerts;

    // Atlas GL textures
    GLuint m_atlasTex[ResourceManager::kNumImages] = {};
    int m_atlasW[ResourceManager::kNumImages] = {};
    int m_atlasH[ResourceManager::kNumImages] = {};
    int m_atlasScale[ResourceManager::kNumImages] = {};

    // LRU Text texture cache
    std::unordered_map<TextCacheKey, TextEntry, TextCacheKeyHash> m_textCache;
    std::list<TextCacheKey> m_textLru;

    // Reusable scratch for sprite leaves
    mutable std::vector<SpriteDrawLeaf> m_leafScratch;
};

} // namespace bt
