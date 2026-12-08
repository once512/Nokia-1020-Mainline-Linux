// SPDX-License-Identifier: GPL-2.0-only
/*
 * lumia-bounce — Native C++/Qt6 Pure-Black AMOLED HD Remake of Nokia Classic Bounce
 * for Nokia Lumia 1020 (RM-875 / eos) running Mainline Linux 6.12 LTS.
 *
 * Features:
 *   - 90° CW landscape fullscreen (1280x768 logical on 768x1280 AMOLED)
 *   - True multi-touch controls (simultaneous walk + jump, thumb-slide D-pad)
 *   - 60 FPS 3-substep circle-vs-tile & exact 45° slope physics
 *   - Authentic Bounce mechanics: Inflate/Deflate, water buoyancy, rubber pads,
 *     spiky patrols, golden 3D-layered hoops, checkpoints, anti-gravity, gates
 *   - Live 1-tap theme switch: Lumia AMOLED HD Night <-> Classic Nokia Blue Sky
 *   - Real-time 48 kHz procedural SFX synth via ALSA dmix / BlueALSA
 */

#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventPoint>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QOpenGLFunctions>
#include <QOpenGLWindow>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QSettings>
#include <QSurfaceFormat>
#include <QTimer>
#include <QTouchEvent>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <sys/syscall.h>
#include <unistd.h>
#include <vector>

#include "audio.h"
#include "levels.h"

#if !defined(__GLIBC__)
/* Bridge renameat2(2) for Alpine v3.24 Qt6 + musl 1.2.6-r3 (zero LD_PRELOAD needed) */
extern "C" int renameat2(int olddirfd, const char *oldpath,
                         int newdirfd, const char *newpath, unsigned int flags) {
    return static_cast<int>(syscall(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags));
}
#endif

namespace {

constexpr float kLW = 1280.0f;
constexpr float kLH = 768.0f;
constexpr float kTile = 48.0f;
constexpr float kSmallR = 18.0f;
constexpr float kBigR = 27.5f;

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;
};

static inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static Vec2 closestPointOnSegment(Vec2 p, Vec2 a, Vec2 b) {
    float abx = b.x - a.x;
    float aby = b.y - a.y;
    float len2 = abx * abx + aby * aby;
    if (len2 < 1e-6f) return a;
    float t = clampf(((p.x - a.x) * abx + (p.y - a.y) * aby) / len2, 0.0f, 1.0f);
    return {a.x + abx * t, a.y + aby * t};
}

static bool pointInTriangle(Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
    auto sign = [](Vec2 p1, Vec2 p2, Vec2 p3) {
        return (p1.x - p3.x) * (p2.y - p3.y) - (p2.x - p3.x) * (p1.y - p3.y);
    };
    float d1 = sign(p, a, b);
    float d2 = sign(p, b, c);
    float d3 = sign(p, c, a);
    bool hasNeg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    bool hasPos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(hasNeg && hasPos);
}

static Vec2 closestPointOnTriangle(Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
    if (pointInTriangle(p, a, b, c)) return p;
    Vec2 q1 = closestPointOnSegment(p, a, b);
    Vec2 q2 = closestPointOnSegment(p, b, c);
    Vec2 q3 = closestPointOnSegment(p, c, a);
    auto d2 = [&](Vec2 q) { return (p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y); };
    Vec2 best = q1;
    float bd = d2(q1);
    if (d2(q2) < bd) { best = q2; bd = d2(q2); }
    if (d2(q3) < bd) { best = q3; }
    return best;
}

struct RingItem {
    int col = 0, row = 0;
    bool horizontal = false;
    bool inWater = false;
    bool collected = false;
    float collectAnim = 0.0f;
};

struct CheckpointItem {
    int col = 0, row = 0;
    bool active = false;
};

struct PatrolHazard {
    float x = 0.0f, y = 0.0f;
    float minPos = 0.0f, maxPos = 0.0f;
    float dir = 1.0f;
    float speed = 135.0f;
    bool vertical = false;
    float spin = 0.0f;
};

struct Particle {
    float x, y, vx, vy;
    float life, maxLife;
    float size;
    QColor color;
};

struct Star {
    float x, y, size, phase, speed;
};

} // namespace

class BounceWindow : public QOpenGLWindow {
    Q_OBJECT
public:
    explicit BounceWindow() : QOpenGLWindow(QOpenGLWindow::NoPartialUpdate) {
        setTitle("Lumia Bounce");

        // Generate subtle AMOLED background stars
        uint32_t s = 0x51A7BEEFu;
        auto rnd = [&]() {
            s = s * 1664525u + 1013904223u;
            return static_cast<float>(s >> 8) / static_cast<float>(1u << 24);
        };
        m_stars.reserve(55);
        for (int i = 0; i < 55; ++i) {
            m_stars.push_back({rnd() * kLW, rnd() * kLH, 1.2f + rnd() * 2.0f,
                               rnd() * 6.28f, 1.0f + rnd() * 2.5f});
        }

        loadProgress();
        loadLevel(m_currentLevel);

        m_audio.start();

        m_elapsed.start();
        m_fpsTimer.start();

        m_timer = new QTimer(this);
        m_timer->setTimerType(Qt::PreciseTimer);
        connect(m_timer, &QTimer::timeout, this, &BounceWindow::onTick);
        m_timer->start(16);
    }

    ~BounceWindow() override {
        m_audio.stop();
    }

    void applyLaunchOptions(int levelOneBased, int themeOverride, bool openSelect) {
        if (themeOverride == 1) m_classicTheme = true;
        else if (themeOverride == 0) m_classicTheme = false;
        m_cachesDirty = true;
        if (levelOneBased >= 1 && levelOneBased <= static_cast<int>(getBounceLevels().size())) {
            loadLevel(levelOneBased - 1);
        }
        if (openSelect) m_overlay = OverlayMode::LevelSelect;
    }

protected:
    void touchEvent(QTouchEvent *ev) override {
        handleTouch(ev);
        ev->accept();
    }

    void mousePressEvent(QMouseEvent *ev) override {
        if (ev->source() != Qt::MouseEventNotSynthesized) return;
        m_mouseDown = true;
        QPointF lp = toLogical(ev->position());
        if (handleUiTap(lp)) return;
        updateControlsFromFingers({{0, lp}});
    }

    void mouseMoveEvent(QMouseEvent *ev) override {
        if (!m_mouseDown || ev->source() != Qt::MouseEventNotSynthesized) return;
        updateControlsFromFingers({{0, toLogical(ev->position())}});
    }

    void mouseReleaseEvent(QMouseEvent *ev) override {
        if (ev->source() != Qt::MouseEventNotSynthesized) return;
        m_mouseDown = false;
        clearTouchControls();
    }

    void keyPressEvent(QKeyEvent *ev) override {
        if (ev->isAutoRepeat()) return;
        switch (ev->key()) {
        case Qt::Key_Left:
        case Qt::Key_A:      m_keyLeft = true; break;
        case Qt::Key_Right:
        case Qt::Key_D:      m_keyRight = true; break;
        case Qt::Key_Up:
        case Qt::Key_W:
        case Qt::Key_Space:  m_keyJump = true; m_jumpBuffer = 0.13f; break;
        case Qt::Key_R:      loadLevel(m_currentLevel); break;
        case Qt::Key_T:      m_classicTheme = !m_classicTheme; m_cachesDirty = true; saveProgress(); break;
        case Qt::Key_Escape: qApp->quit(); break;
        default: break;
        }
    }

    void keyReleaseEvent(QKeyEvent *ev) override {
        if (ev->isAutoRepeat()) return;
        switch (ev->key()) {
        case Qt::Key_Left:
        case Qt::Key_A:     m_keyLeft = false; break;
        case Qt::Key_Right:
        case Qt::Key_D:     m_keyRight = false; break;
        case Qt::Key_Up:
        case Qt::Key_W:
        case Qt::Key_Space: m_keyJump = false; break;
        default: break;
        }
    }

    void paintGL() override {
        if (m_cachesDirty) rebuildCaches();

        auto *gl = context() ? context()->functions() : nullptr;
        if (gl) {
            gl->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            gl->glClear(GL_COLOR_BUFFER_BIT);
        }

        QPainter p(this);
        // All sprites & static level strips are pre-baked with full Antialiasing into QImage textures!
        // Keeping Antialiasing OFF on the live GLES2 pass avoids FD220 stencil-mask artifacts & boosts FPS to locked 60!
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setRenderHint(QPainter::SmoothPixmapTransform, false);

        // Rotate 90° CW into 1280x768 landscape canvas (DIRECT zero-copy Adreno 225 EGL!)
        const float w = static_cast<float>(width());
        const float h = static_cast<float>(height());
        p.translate(w, 0.0f);
        p.rotate(90.0f);
        p.scale(h / kLW, w / kLH);

        drawBackground(p);

        p.save();
        float shakeX = 0.0f, shakeY = 0.0f;
        if (m_shakeTimer > 0.0f) {
            float mag = m_shakeTimer * 28.0f;
            shakeX = std::sin(m_time * 95.0f) * mag;
            shakeY = std::cos(m_time * 110.0f) * mag;
        }
        p.translate(-m_camX + shakeX, -m_camY + shakeY);

        // Hardware-blitted static level texture strips (bricks, slopes, spikes)!
        for (int i = 0; i < static_cast<int>(m_levelStrips.size()); ++i) {
            float sx = i * 1024.0f;
            if (sx + m_levelStrips[i].width() < m_camX || sx > m_camX + kLW) continue;
            p.drawImage(QPointF(sx, 0.0f), m_levelStrips[i]);
        }
        drawDynamicTiles(p, false); // rubber pads, pumps, powerups, gates
        drawCheckpoints(p);
        drawRings(p, false);        // back half of hoops
        drawPatrols(p);
        if (!m_dead) drawBall(p);
        drawRings(p, true);         // front half of hoops (ball passes through!)
        drawDynamicTiles(p, true);  // translucent animated water surface overlay
        drawParticles(p);
        p.restore();

        drawHud(p);
        drawTouchControls(p);

        if (m_hintTimer > 0.0f && m_overlay == OverlayMode::None) {
            drawHintBanner(p);
        }
        if (m_overlay != OverlayMode::None) {
            drawModalOverlay(p);
        }

        // FPS counter
        ++m_fpsFrames;
        qint64 ms = m_fpsTimer.elapsed();
        if (ms >= 500) {
            m_fps = static_cast<float>(m_fpsFrames) * 1000.0f / static_cast<float>(ms);
            m_fpsFrames = 0;
            m_fpsTimer.restart();
        }
    }

private:
    enum class OverlayMode { None, LevelSelect, StageClear, GameOver, AllCleared };

    // Logical button rectangles in 1280x768 coordinates
    QRectF btnThemeRect()  const { return QRectF(836, 12, 102, 46); }
    QRectF btnAudioRect()  const { return QRectF(946, 12,  76, 46); }
    QRectF btnLevelsRect() const { return QRectF(1030, 12, 78, 46); }
    QRectF btnResetRect()  const { return QRectF(1116, 12, 74, 46); }
    QRectF btnExitRect()   const { return QRectF(1198, 12, 70, 46); }

    struct FingerPt { int id; QPointF pos; };

    static constexpr float kJoyBaseR      = 82.0f;
    static constexpr float kJoyFollowDist = 96.0f;
    static constexpr float kJoyDeadzone   = 14.0f;

    QPointF toLogical(const QPointF &phys) const {
        const float w = std::max(1.0f, static_cast<float>(width()));
        const float h = std::max(1.0f, static_cast<float>(height()));
        float lx = static_cast<float>(phys.y()) * (kLW / h);
        float ly = (w - static_cast<float>(phys.x())) * (kLH / w);
        return QPointF(lx, ly);
    }

    void clearTouchControls() {
        m_touchLeft = m_touchRight = m_touchJump = false;
        m_joyActive = false;
        m_joyFingerId = -1;
    }

    void handleTouch(QTouchEvent *ev) {
        std::vector<FingerPt> activePts;
        for (const QEventPoint &pt : ev->points()) {
            QPointF lp = toLogical(pt.position());
            if (pt.state() == QEventPoint::Pressed) {
                if (handleUiTap(lp)) {
                    clearTouchControls();
                    return;
                }
            }
            if (pt.state() != QEventPoint::Released) {
                activePts.push_back({pt.id(), lp});
            }
        }
        updateControlsFromFingers(activePts);
    }

    bool handleUiTap(const QPointF &lp) {
        if (m_overlay == OverlayMode::LevelSelect) {
            // Level cards 5x2 grid
            for (int i = 0; i < static_cast<int>(getBounceLevels().size()); ++i) {
                int col = i % 5;
                int row = i / 5;
                QRectF card(140 + col * 204, 186 + row * 194, 186, 172);
                if (card.contains(lp)) {
                    m_audio.play(BounceSfx::Click);
                    m_overlay = OverlayMode::None;
                    m_lives = 3;
                    m_score = 0;
                    loadLevel(i);
                    return true;
                }
            }
            QRectF closeBtn(540, 610, 200, 66);
            if (closeBtn.contains(lp) || !QRectF(100, 90, 1080, 600).contains(lp)) {
                m_audio.play(BounceSfx::Click);
                m_overlay = OverlayMode::None;
                return true;
            }
            return true;
        }

        if (m_overlay == OverlayMode::StageClear) {
            QRectF nextBtn(660, 468, 250, 74);
            QRectF replayBtn(370, 468, 250, 74);
            if (nextBtn.contains(lp)) {
                m_audio.play(BounceSfx::Click);
                m_overlay = OverlayMode::None;
                int nextIdx = m_currentLevel + 1;
                if (nextIdx >= static_cast<int>(getBounceLevels().size())) nextIdx = 0;
                loadLevel(nextIdx);
                return true;
            }
            if (replayBtn.contains(lp)) {
                m_audio.play(BounceSfx::Click);
                m_overlay = OverlayMode::None;
                loadLevel(m_currentLevel);
                return true;
            }
            return true;
        }

        if (m_overlay == OverlayMode::GameOver || m_overlay == OverlayMode::AllCleared) {
            QRectF retryBtn(660, 468, 250, 74);
            QRectF lvBtn(370, 468, 250, 74);
            if (retryBtn.contains(lp)) {
                bool wasAll = (m_overlay == OverlayMode::AllCleared);
                m_audio.play(BounceSfx::Click);
                m_overlay = OverlayMode::None;
                m_lives = 3;
                m_score = 0;
                loadLevel(wasAll ? 0 : m_currentLevel);
                return true;
            }
            if (lvBtn.contains(lp)) {
                m_audio.play(BounceSfx::Click);
                m_overlay = OverlayMode::LevelSelect;
                return true;
            }
            return true;
        }

        // Top HUD buttons
        if (btnThemeRect().contains(lp)) {
            m_classicTheme = !m_classicTheme;
            m_cachesDirty = true;
            m_audio.play(BounceSfx::Click);
            saveProgress();
            return true;
        }
        if (btnAudioRect().contains(lp)) {
            m_audio.setMuted(!m_audio.isMuted());
            if (!m_audio.isMuted()) m_audio.play(BounceSfx::Click);
            return true;
        }
        if (btnLevelsRect().contains(lp)) {
            m_audio.play(BounceSfx::Click);
            m_overlay = OverlayMode::LevelSelect;
            return true;
        }
        if (btnResetRect().contains(lp)) {
            m_audio.play(BounceSfx::Click);
            m_lives = 3;
            loadLevel(m_currentLevel);
            return true;
        }
        if (btnExitRect().contains(lp)) {
            qApp->quit();
            return true;
        }
        return false;
    }

    void updateControlsFromFingers(const std::vector<FingerPt> &pts) {
        if (m_overlay != OverlayMode::None) {
            clearTouchControls();
            return;
        }
        bool left = false, right = false, jump = false;
        QPointF jumpPos;

        // Release floating joystick if its tracking finger lifted
        if (m_joyActive) {
            bool stillDown = false;
            for (const auto &f : pts) {
                if (f.id == m_joyFingerId) { stillDown = true; break; }
            }
            if (!stillDown) {
                m_joyActive = false;
                m_joyFingerId = -1;
            }
        }

        for (const auto &f : pts) {
            // Skip top HUD bar when starting a new gesture
            if ((!m_joyActive || f.id != m_joyFingerId) && f.pos.y() < 68.0f) {
                continue;
            }
            if (m_joyActive && f.id == m_joyFingerId) {
                m_joyCur = f.pos;
                float dx = static_cast<float>(m_joyCur.x() - m_joyOrigin.x());
                float dy = static_cast<float>(m_joyCur.y() - m_joyOrigin.y());
                float dist = std::hypot(dx, dy);
                if (dist > kJoyFollowDist) {
                    float pull = (dist - kJoyFollowDist) / dist;
                    float nx = clampf(static_cast<float>(m_joyOrigin.x()) + dx * pull, kJoyBaseR + 8.0f, kLW * 0.48f);
                    float ny = clampf(static_cast<float>(m_joyOrigin.y()) + dy * pull, 96.0f, kLH - kJoyBaseR - 8.0f);
                    m_joyOrigin = QPointF(nx, ny);
                    dx = static_cast<float>(m_joyCur.x() - m_joyOrigin.x());
                }
                if (dx < -kJoyDeadzone) left = true;
                else if (dx > kJoyDeadzone) right = true;
                continue;
            }
            // Left half: spawn hidden floating dynamic joystick right under thumb
            if (f.pos.x() < kLW * 0.50f && !m_joyActive) {
                m_joyActive = true;
                m_joyFingerId = f.id;
                float ox = clampf(static_cast<float>(f.pos.x()), kJoyBaseR + 8.0f, kLW * 0.46f);
                float oy = clampf(static_cast<float>(f.pos.y()), 96.0f, kLH - kJoyBaseR - 8.0f);
                m_joyOrigin = QPointF(ox, oy);
                m_joyCur = f.pos;
                continue;
            }
            // Right half: tap/hold anywhere to jump
            if (f.pos.x() >= kLW * 0.50f) {
                jump = true;
                jumpPos = f.pos;
            }
        }
        if (jump && !m_touchJump) {
            m_jumpBuffer = 0.13f;
            m_jumpRipplePos = jumpPos;
            m_jumpRippleTimer = 0.18f;
        }
        m_touchLeft = left;
        m_touchRight = right;
        m_touchJump = jump;
    }

    void loadProgress() {
        QDir().mkpath("/root/.config");
        QSettings st("/root/.config/lumia-bounce.ini", QSettings::IniFormat);
        m_classicTheme = st.value("theme/classic", false).toBool();
        m_currentLevel = clampf(st.value("progress/lastLevel", 0).toInt(),
                                0, static_cast<int>(getBounceLevels().size()) - 1);
        m_bestScores.assign(getBounceLevels().size(), 0);
        m_cleared.assign(getBounceLevels().size(), false);
        for (int i = 0; i < static_cast<int>(getBounceLevels().size()); ++i) {
            m_bestScores[i] = st.value(QString("level%1/best").arg(i), 0).toInt();
            m_cleared[i]    = st.value(QString("level%1/cleared").arg(i), false).toBool();
        }
    }

    void saveProgress() {
        QDir().mkpath("/root/.config");
        QSettings st("/root/.config/lumia-bounce.ini", QSettings::IniFormat);
        st.setValue("theme/classic", m_classicTheme);
        st.setValue("progress/lastLevel", m_currentLevel);
        for (int i = 0; i < static_cast<int>(m_bestScores.size()); ++i) {
            st.setValue(QString("level%1/best").arg(i), m_bestScores[i]);
            st.setValue(QString("level%1/cleared").arg(i), static_cast<bool>(m_cleared[i]));
        }
        st.sync();
    }

    char tileAt(int c, int r) const {
        if (r < 0 || r >= m_rows || c < 0 || c >= m_cols) return '#';
        return m_grid[r][c];
    }

    bool isSolidTile(char ch) const {
        if (ch == '#' || ch == 'B') return true;
        if (ch == 'E' && m_gateOpen < 0.85f) return true;
        return false;
    }

    bool isSlopeTile(char ch) const {
        return ch == '/' || ch == '\\' || ch == '(' || ch == ')';
    }

    bool isWaterTile(char ch) const {
        return ch == '~' || ch == 'W';
    }

    bool isSpikeTile(char ch) const {
        return ch == '^' || ch == 'v' || ch == '<' || ch == '>';
    }

    void loadLevel(int idx) {
        const auto &levels = getBounceLevels();
        m_currentLevel = std::max(0, std::min(idx, static_cast<int>(levels.size()) - 1));
        const LevelDef &def = levels[m_currentLevel];

        m_grid = def.rows;
        m_rows = static_cast<int>(m_grid.size());
        m_cols = m_rows > 0 ? static_cast<int>(m_grid[0].size()) : 0;

        m_rings.clear();
        m_checkpoints.clear();
        m_patrols.clear();
        m_particles.clear();

        m_spawnX = kTile * 2.5f;
        m_spawnY = kTile * 2.5f;
        m_spawnBig = def.startBig;

        for (int r = 0; r < m_rows; ++r) {
            for (int c = 0; c < m_cols; ++c) {
                char &ch = m_grid[r][c];
                if (ch == 'S') {
                    m_spawnX = (c + 0.5f) * kTile;
                    m_spawnY = (r + 0.5f) * kTile;
                    ch = '.';
                } else if (ch == 'O' || ch == '=' || ch == 'W') {
                    m_rings.push_back({c, r, ch == '=', ch == 'W', false, 0.0f});
                    ch = (ch == 'W') ? '~' : '.';
                } else if (ch == 'C') {
                    m_checkpoints.push_back({c, r, false});
                    ch = '.';
                } else if (ch == 'M' || ch == 'V') {
                    PatrolHazard ph;
                    ph.vertical = (ch == 'V');
                    ph.x = (c + 0.5f) * kTile;
                    ph.y = (r + 0.5f) * kTile;
                    ch = '.';
                    if (!ph.vertical) {
                        int lc = c, rc = c;
                        while (lc > 0 && !isSolidTile(m_grid[r][lc - 1]) && !isSlopeTile(m_grid[r][lc - 1])) --lc;
                        while (rc < m_cols - 1 && !isSolidTile(m_grid[r][rc + 1]) && !isSlopeTile(m_grid[r][rc + 1])) ++rc;
                        ph.minPos = (lc + 0.5f) * kTile;
                        ph.maxPos = (rc + 0.5f) * kTile;
                        ph.speed = 130.0f;
                    } else {
                        int ur = r, dr = r;
                        while (ur > 0 && !isSolidTile(m_grid[ur - 1][c]) && !isSlopeTile(m_grid[ur - 1][c])) --ur;
                        while (dr < m_rows - 1 && !isSolidTile(m_grid[dr + 1][c]) && !isSlopeTile(m_grid[dr + 1][c])) ++dr;
                        ph.minPos = (ur + 0.5f) * kTile;
                        ph.maxPos = (dr + 0.5f) * kTile;
                        ph.speed = 120.0f;
                    }
                    m_patrols.push_back(ph);
                }
            }
        }

        m_ringsCollected = 0;
        m_gateOpen = 0.0f;
        m_gateAnnounced = false;
        m_levelTime = 0.0f;
        m_hintTimer = 4.6f;
        m_lowGravTimer = 0.0f;
        m_padPulse = 0.0f;
        m_cachesDirty = true;

        respawnAtCheckpoint(true);
        saveProgress();
    }

    void respawnAtCheckpoint(bool snapCamera) {
        m_bx = m_spawnX;
        m_by = m_spawnY;
        m_vx = 0.0f;
        m_vy = 0.0f;
        m_isBig = m_spawnBig;
        m_renderR = m_isBig ? kBigR : kSmallR;
        m_ballAngle = 0.0f;
        m_squashX = 1.0f;
        m_squashY = 1.0f;
        m_grounded = false;
        m_inWater = false;
        m_coyote = 0.0f;
        m_jumpBuffer = 0.0f;
        m_dead = false;
        m_deadTimer = 0.0f;
        m_lowGravTimer = 0.0f;

        if (snapCamera) {
            updateCamera(1.0f);
        }
    }

    void spawnBurst(float x, float y, const QColor &col, int count, float speedMin, float speedMax, float sizeMin = 3.0f, float sizeMax = 7.0f) {
        uint32_t s = static_cast<uint32_t>(m_time * 10000.0f) ^ static_cast<uint32_t>(x * 37.0f) ^ static_cast<uint32_t>(m_particles.size() * 97);
        auto rnd = [&]() {
            s = s * 1664525u + 1013904223u;
            return static_cast<float>(s >> 8) / static_cast<float>(1u << 24);
        };
        for (int i = 0; i < count; ++i) {
            float a = rnd() * 6.283185f;
            float sp = speedMin + rnd() * (speedMax - speedMin);
            float lf = 0.30f + rnd() * 0.45f;
            m_particles.push_back({x, y, std::cos(a) * sp, std::sin(a) * sp - 40.0f,
                                   lf, lf, sizeMin + rnd() * (sizeMax - sizeMin), col});
        }
        if (m_particles.size() > 260) {
            m_particles.erase(m_particles.begin(), m_particles.begin() + (m_particles.size() - 260));
        }
    }

    void killBall() {
        if (m_dead) return;
        m_dead = true;
        m_deadTimer = 0.85f;
        m_shakeTimer = 0.30f;
        m_audio.play(BounceSfx::Pop);
        spawnBurst(m_bx, m_by, QColor("#FF2A3C"), 24, 90.0f, 360.0f, 4.0f, 9.0f);
        spawnBurst(m_bx, m_by, QColor("#FFFFFF"), 10, 60.0f, 220.0f, 2.5f, 5.5f);
        --m_lives;
    }

    void onTick() {
        qint64 ns = m_elapsed.nsecsElapsed();
        m_elapsed.restart();
        float dt = clampf(static_cast<float>(ns) * 1e-9f, 0.001f, 0.045f);
        m_time += dt;
        if (m_jumpRippleTimer > 0.0f) {
            m_jumpRippleTimer = std::max(0.0f, m_jumpRippleTimer - dt);
        }

        if (m_overlay == OverlayMode::None) {
            if (m_hintTimer > 0.0f) m_hintTimer = std::max(0.0f, m_hintTimer - dt);
            if (m_shakeTimer > 0.0f) m_shakeTimer = std::max(0.0f, m_shakeTimer - dt);
            if (m_padPulse > 0.0f) m_padPulse = std::max(0.0f, m_padPulse - dt * 3.5f);
            if (m_lowGravTimer > 0.0f) m_lowGravTimer = std::max(0.0f, m_lowGravTimer - dt);

            if (m_ringsCollected >= static_cast<int>(m_rings.size())) {
                m_gateOpen = std::min(1.0f, m_gateOpen + dt * 1.8f);
            }

            // Update patrols even while respawning
            for (auto &ph : m_patrols) {
                ph.spin += dt * 4.5f;
                if (!ph.vertical) {
                    ph.x += ph.dir * ph.speed * dt;
                    if (ph.x >= ph.maxPos) { ph.x = ph.maxPos; ph.dir = -1.0f; }
                    else if (ph.x <= ph.minPos) { ph.x = ph.minPos; ph.dir = 1.0f; }
                } else {
                    ph.y += ph.dir * ph.speed * dt;
                    if (ph.y >= ph.maxPos) { ph.y = ph.maxPos; ph.dir = -1.0f; }
                    else if (ph.y <= ph.minPos) { ph.y = ph.minPos; ph.dir = 1.0f; }
                }
            }

            if (m_dead) {
                m_deadTimer -= dt;
                if (m_deadTimer <= 0.0f) {
                    if (m_lives > 0) {
                        respawnAtCheckpoint(false);
                    } else {
                        m_overlay = OverlayMode::GameOver;
                    }
                }
            } else {
                m_levelTime += dt;
                stepPhysics(dt);
            }

            updateCamera(clampf(dt * 7.5f, 0.05f, 1.0f));
        }

        // Update particles
        for (auto &pt : m_particles) {
            pt.x += pt.vx * dt;
            pt.y += pt.vy * dt;
            pt.vy += 460.0f * dt;
            pt.life -= dt;
        }
        m_particles.erase(
            std::remove_if(m_particles.begin(), m_particles.end(),
                           [](const Particle &pt) { return pt.life <= 0.0f; }),
            m_particles.end());

        // Animate collected rings
        for (auto &rg : m_rings) {
            if (rg.collected && rg.collectAnim < 1.0f) {
                rg.collectAnim = std::min(1.0f, rg.collectAnim + dt * 3.5f);
            }
        }

        update();
    }

    void stepPhysics(float dt) {
        const bool moveL = m_touchLeft || m_keyLeft;
        const bool moveR = m_touchRight || m_keyRight;
        const bool jumpHeld = m_touchJump || m_keyJump;

        const float targetR = m_isBig ? kBigR : kSmallR;
        m_renderR += (targetR - m_renderR) * clampf(dt * 14.0f, 0.0f, 1.0f);
        m_squashX += (1.0f - m_squashX) * clampf(dt * 14.0f, 0.0f, 1.0f);
        m_squashY += (1.0f - m_squashY) * clampf(dt * 14.0f, 0.0f, 1.0f);

        if (m_jumpBuffer > 0.0f) m_jumpBuffer = std::max(0.0f, m_jumpBuffer - dt);
        if (m_coyote > 0.0f) m_coyote = std::max(0.0f, m_coyote - dt);

        constexpr int kSubsteps = 3;
        const float sdt = dt / static_cast<float>(kSubsteps);
        const float r = targetR;

        for (int step = 0; step < kSubsteps; ++step) {
            // Check water state at ball center and lower hemisphere
            int cc = static_cast<int>(std::floor(m_bx / kTile));
            int cr = static_cast<int>(std::floor(m_by / kTile));
            int crLow = static_cast<int>(std::floor((m_by + r * 0.45f) / kTile));
            bool centerWater = isWaterTile(tileAt(cc, cr));
            bool lowWater = isWaterTile(tileAt(cc, crLow));
            bool nowWater = centerWater || lowWater;

            if (nowWater && !m_inWater && std::fabs(m_vy) > 110.0f) {
                m_audio.play(BounceSfx::Splash);
                spawnBurst(m_bx, m_by + r * 0.4f, QColor("#5EE7FF"), 12, 60.0f, 200.0f, 3.0f, 6.0f);
            }
            m_inWater = nowWater;

            // Horizontal acceleration & friction
            const float maxVx = m_isBig ? 285.0f : 325.0f;
            const float accel = m_grounded ? 1950.0f : (m_inWater ? 1100.0f : 1350.0f);
            if (moveL && !moveR) {
                m_vx = std::max(-maxVx, m_vx - accel * sdt);
            } else if (moveR && !moveL) {
                m_vx = std::min(maxVx, m_vx + accel * sdt);
            } else {
                float damp = m_grounded ? 0.002f : (m_inWater ? 0.08f : 0.35f);
                m_vx *= std::pow(damp, sdt);
                if (std::fabs(m_vx) < 4.0f) m_vx = 0.0f;
            }

            // Gravity / Water buoyancy
            float grav = (m_lowGravTimer > 0.0f) ? 680.0f : 1380.0f;
            if (m_inWater) {
                if (m_isBig) {
                    // Big ball floats strongly upward!
                    float above = isWaterTile(tileAt(cc, cr - 1)) ? 1.0f : 0.0f;
                    if (centerWater && above > 0.5f) {
                        m_vy -= 1420.0f * sdt;
                    } else if (centerWater) {
                        // Gently bob near top surface of water tile
                        float surfY = cr * kTile + 14.0f;
                        float err = surfY - m_by;
                        m_vy += (err * 22.0f - m_vy * 5.0f) * sdt;
                    } else {
                        // Slightly above surface
                        m_vy += 450.0f * sdt;
                    }
                    m_vy = clampf(m_vy, -460.0f, 380.0f);
                    // Allow launching right off the water surface when Big!
                    if (m_by <= cr * kTile + 26.0f && !isWaterTile(tileAt(cc, cr - 1))) {
                        m_coyote = 0.12f;
                    }
                } else {
                    // Small ball gently sinks in water
                    m_vy += (grav * 0.38f) * sdt;
                    m_vy *= std::pow(0.18f, sdt);
                    if (m_vy > 280.0f) m_vy = 280.0f;
                }
            } else {
                m_vy += grav * sdt;
                if (m_vy > 920.0f) m_vy = 920.0f;
            }

            // Jump trigger (ground / coyote / big-ball surface / small-ball gentle swim-hop)
            if (m_jumpBuffer > 0.0f) {
                if (m_coyote > 0.0f) {
                    float jumpV = m_isBig ? -615.0f : -605.0f;
                    if (m_lowGravTimer > 0.0f) jumpV *= 1.08f;
                    m_vy = jumpV;
                    m_grounded = false;
                    m_coyote = 0.0f;
                    m_jumpBuffer = 0.0f;
                    m_squashX = 0.78f;
                    m_squashY = 1.24f;
                    m_audio.play(BounceSfx::Jump);
                } else if (m_inWater && !m_isBig) {
                    // Subtle swim kick for small ball underwater
                    m_vy = -345.0f;
                    m_jumpBuffer = 0.0f;
                    m_squashX = 0.85f;
                    m_squashY = 1.16f;
                    m_audio.play(BounceSfx::Splash, 0.7f);
                }
            }

            // Variable jump height when releasing jump early
            if (!jumpHeld && m_vy < -260.0f && !m_inWater && m_padPulse <= 0.0f) {
                m_vy *= std::pow(0.08f, sdt);
            }

            // Integrate position
            m_bx += m_vx * sdt;
            m_by += m_vy * sdt;
            m_ballAngle += (m_vx * sdt) / std::max(10.0f, r);

            // Resolve collisions (2 passes to prevent corner snagging)
            bool hitGroundThisStep = false;
            for (int pass = 0; pass < 2; ++pass) {
                int c0 = std::max(0, static_cast<int>(std::floor((m_bx - r - 2) / kTile)));
                int c1 = std::min(m_cols - 1, static_cast<int>(std::floor((m_bx + r + 2) / kTile)));
                int r0 = std::max(0, static_cast<int>(std::floor((m_by - r - 2) / kTile)));
                int r1 = std::min(m_rows - 1, static_cast<int>(std::floor((m_by + r + 2) / kTile)));

                for (int tr = r0; tr <= r1; ++tr) {
                    for (int tc = c0; tc <= c1; ++tc) {
                        char ch = m_grid[tr][tc];
                        float tx = tc * kTile;
                        float ty = tr * kTile;

                        if (isSolidTile(ch)) {
                            float qx = clampf(m_bx, tx, tx + kTile);
                            float qy = clampf(m_by, ty, ty + kTile);
                            float dx = m_bx - qx;
                            float dy = m_by - qy;
                            float d2 = dx * dx + dy * dy;
                            if (d2 < r * r) {
                                float dist = std::sqrt(d2);
                                float nx = 0.0f, ny = -1.0f;
                                if (dist > 1e-4f) {
                                    nx = dx / dist;
                                    ny = dy / dist;
                                } else {
                                    // Inside tile center fallback: push toward nearest edge
                                    float dl = std::fabs(m_bx - tx);
                                    float dr = std::fabs((tx + kTile) - m_bx);
                                    float dtE = std::fabs(m_by - ty);
                                    float dbE = std::fabs((ty + kTile) - m_by);
                                    float mn = std::min({dl, dr, dtE, dbE});
                                    if (mn == dtE) { nx = 0; ny = -1; }
                                    else if (mn == dbE) { nx = 0; ny = 1; }
                                    else if (mn == dl) { nx = -1; ny = 0; }
                                    else { nx = 1; ny = 0; }
                                }
                                float pen = r - dist;
                                m_bx += nx * pen;
                                m_by += ny * pen;

                                float vn = m_vx * nx + m_vy * ny;
                                if (vn < 0.0f) {
                                    if (ny < -0.55f) {
                                        if (ch == 'B') {
                                            // Rubber Trampoline super bounce!
                                            float boost = jumpHeld ? 920.0f : 790.0f;
                                            if (m_isBig) boost *= 0.90f;
                                            m_vy = -std::max(std::fabs(vn) * 1.15f, boost);
                                            m_grounded = false;
                                            m_coyote = 0.0f;
                                            m_padPulse = 1.0f;
                                            m_squashX = 1.32f;
                                            m_squashY = 0.68f;
                                            m_audio.play(BounceSfx::BouncePad);
                                            spawnBurst(m_bx, ty, QColor("#00D8FF"), 10, 60.0f, 200.0f, 3.0f, 6.0f);
                                        } else {
                                            hitGroundThisStep = true;
                                            if (std::fabs(vn) > 210.0f && !jumpHeld) {
                                                // Classic subtle rubber bounce on hard landings
                                                m_vy = -vn * 0.26f;
                                                float sq = clampf(std::fabs(vn) / 1400.0f, 0.06f, 0.25f);
                                                m_squashX = 1.0f + sq;
                                                m_squashY = 1.0f - sq;
                                                m_audio.play(BounceSfx::Land, clampf(std::fabs(vn) / 600.0f, 0.25f, 1.0f));
                                            } else {
                                                m_vy = 0.0f;
                                            }
                                        }
                                    } else {
                                        // Wall or ceiling collision
                                        float rest = (ch == 'B') ? 0.85f : 0.15f;
                                        m_vx -= (1.0f + rest) * vn * nx;
                                        m_vy -= (1.0f + rest) * vn * ny;
                                    }
                                }
                            }
                        } else if (isSlopeTile(ch)) {
                            Vec2 a, b, c;
                            if (ch == '/') {
                                a = {tx + kTile, ty};
                                b = {tx, ty + kTile};
                                c = {tx + kTile, ty + kTile};
                            } else if (ch == '\\') {
                                a = {tx, ty};
                                b = {tx, ty + kTile};
                                c = {tx + kTile, ty + kTile};
                            } else if (ch == '(') {
                                a = {tx, ty};
                                b = {tx + kTile, ty};
                                c = {tx + kTile, ty + kTile};
                            } else { // ')'
                                a = {tx, ty};
                                b = {tx + kTile, ty};
                                c = {tx, ty + kTile};
                            }
                            Vec2 q = closestPointOnTriangle({m_bx, m_by}, a, b, c);
                            float dx = m_bx - q.x;
                            float dy = m_by - q.y;
                            float d2 = dx * dx + dy * dy;
                            if (d2 < r * r) {
                                float dist = std::sqrt(d2);
                                float nx = (dist > 1e-4f) ? dx / dist : ((ch == '/') ? -0.707f : 0.707f);
                                float ny = (dist > 1e-4f) ? dy / dist : -0.707f;
                                float pen = r - dist;
                                m_bx += nx * pen;
                                m_by += ny * pen;
                                float vn = m_vx * nx + m_vy * ny;
                                if (vn < 0.0f) {
                                    m_vx -= vn * nx;
                                    m_vy -= vn * ny;
                                }
                                if (ny < -0.45f) hitGroundThisStep = true;
                            }
                        }
                    }
                }
            }

            m_grounded = hitGroundThisStep;
            if (m_grounded) m_coyote = 0.10f;

            // Interactive triggers (inflator, deflator, spikes, powerups, exit gate)
            int c0 = std::max(0, static_cast<int>(std::floor((m_bx - r) / kTile)));
            int c1 = std::min(m_cols - 1, static_cast<int>(std::floor((m_bx + r) / kTile)));
            int r0 = std::max(0, static_cast<int>(std::floor((m_by - r) / kTile)));
            int r1 = std::min(m_rows - 1, static_cast<int>(std::floor((m_by + r) / kTile)));
            for (int tr = r0; tr <= r1; ++tr) {
                for (int tc = c0; tc <= c1; ++tc) {
                    char ch = m_grid[tr][tc];
                    float tx = tc * kTile;
                    float ty = tr * kTile;

                    if (ch == '+' && !m_isBig) {
                        // Inflate! Gently nudge away from tight floor so no clipping
                        m_isBig = true;
                        m_by -= (kBigR - kSmallR) * 0.5f;
                        m_squashX = 1.32f;
                        m_squashY = 1.32f;
                        m_audio.play(BounceSfx::Inflate);
                        spawnBurst(tx + kTile * 0.5f, ty + kTile * 0.5f, QColor("#00E5FF"), 14, 50.0f, 190.0f);
                    } else if (ch == '-' && m_isBig) {
                        m_isBig = false;
                        m_squashX = 0.72f;
                        m_squashY = 0.72f;
                        m_audio.play(BounceSfx::Deflate);
                        spawnBurst(tx + kTile * 0.5f, ty + kTile * 0.5f, QColor("#FFD166"), 14, 50.0f, 180.0f);
                    } else if (ch == 'G') {
                        m_lowGravTimer = 9.0f;
                        m_grid[tr][tc] = '.';
                        m_audio.play(BounceSfx::Checkpoint);
                        spawnBurst(tx + kTile * 0.5f, ty + kTile * 0.5f, QColor("#B388FF"), 18, 70.0f, 240.0f);
                    } else if (isSpikeTile(ch)) {
                        // Generous fair inner spike hitbox
                        QRectF sb(tx + 10.0f, ty + 10.0f, kTile - 20.0f, kTile - 20.0f);
                        float qx = clampf(m_bx, static_cast<float>(sb.left()), static_cast<float>(sb.right()));
                        float qy = clampf(m_by, static_cast<float>(sb.top()), static_cast<float>(sb.bottom()));
                        float dx = m_bx - qx, dy = m_by - qy;
                        if (dx * dx + dy * dy < (r * 0.85f) * (r * 0.85f)) {
                            killBall();
                            return;
                        }
                    } else if (ch == 'E' && m_gateOpen >= 0.85f) {
                        // Stage clear!
                        onStageClear();
                        return;
                    }
                }
            }

            // Collect golden rings
            for (auto &rg : m_rings) {
                if (rg.collected) continue;
                float rx = (rg.col + 0.5f) * kTile;
                float ry = (rg.row + 0.5f) * kTile;
                float dx = m_bx - rx, dy = m_by - ry;
                float hitR = r + 15.0f;
                if (dx * dx + dy * dy < hitR * hitR) {
                    rg.collected = true;
                    ++m_ringsCollected;
                    m_score += 500;
                    spawnBurst(rx, ry, QColor("#FFD60A"), 16, 60.0f, 230.0f, 3.0f, 6.5f);
                    if (m_ringsCollected >= static_cast<int>(m_rings.size()) && !m_gateAnnounced) {
                        m_gateAnnounced = true;
                        m_audio.play(BounceSfx::AllRings);
                    } else {
                        m_audio.play(BounceSfx::Ring);
                    }
                }
            }

            // Checkpoints
            for (auto &cp : m_checkpoints) {
                if (cp.active) continue;
                float cx = (cp.col + 0.5f) * kTile;
                float cy = (cp.row + 0.5f) * kTile;
                float dx = m_bx - cx, dy = m_by - cy;
                if (dx * dx + dy * dy < (r + 18.0f) * (r + 18.0f)) {
                    cp.active = true;
                    m_spawnX = cx;
                    m_spawnY = cy;
                    m_spawnBig = m_isBig;
                    m_score += 200;
                    m_audio.play(BounceSfx::Checkpoint);
                    spawnBurst(cx, cy, QColor("#00E5FF"), 18, 60.0f, 220.0f);
                }
            }

            // Patrol spider hazards
            for (const auto &ph : m_patrols) {
                float dx = m_bx - ph.x;
                float dy = m_by - ph.y;
                float hitR = r + 17.0f;
                if (dx * dx + dy * dy < hitR * hitR) {
                    killBall();
                    return;
                }
            }
        }
    }

    void onStageClear() {
        int timeBonus = std::max(0, 1500 - static_cast<int>(m_levelTime * 20.0f));
        int lifeBonus = m_lives * 300;
        m_lastStageScore = m_score + timeBonus + lifeBonus;
        m_score = m_lastStageScore;
        m_cleared[m_currentLevel] = true;
        if (m_score > m_bestScores[m_currentLevel]) {
            m_bestScores[m_currentLevel] = m_score;
        }
        saveProgress();
        m_audio.play(BounceSfx::Win);
        spawnBurst(m_bx, m_by, QColor("#00FF87"), 28, 90.0f, 340.0f, 4.0f, 8.0f);
        spawnBurst(m_bx, m_by, QColor("#FFD60A"), 20, 70.0f, 280.0f, 4.0f, 7.0f);

        if (m_currentLevel == static_cast<int>(getBounceLevels().size()) - 1) {
            m_overlay = OverlayMode::AllCleared;
        } else {
            m_overlay = OverlayMode::StageClear;
        }
    }

    void updateCamera(float alpha) {
        float mapW = m_cols * kTile;
        float mapH = m_rows * kTile;
        float lookAhead = clampf(m_vx * 0.25f, -80.0f, 80.0f);

        float targetX = m_bx + lookAhead - kLW * 0.5f;
        if (mapW <= kLW) targetX = -(kLW - mapW) * 0.5f;
        else targetX = clampf(targetX, 0.0f, mapW - kLW);

        // Keep 12-13 row levels neatly framed between top HUD (62px) and bottom controls!
        float targetY = m_by - kLH * 0.46f;
        if (mapH <= kLH - 104.0f) {
            targetY = -62.0f;
        } else {
            targetY = clampf(targetY, -62.0f, mapH - kLH + 92.0f);
        }

        m_camX += (targetX - m_camX) * alpha;
        m_camY += (targetY - m_camY) * alpha;
    }

    QImage bakeJoystickKnob(bool active) {
        QImage img(72, 72, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.translate(36, 36);
        p.setBrush(active ? QColor(0, 216, 255, 175) : QColor(235, 248, 255, 115));
        p.setPen(QPen(QColor(255, 255, 255, 235), 2.8f));
        p.drawEllipse(QPointF(0, 0), 26.0f, 26.0f);
        return img;
    }

    QImage bakeJumpRipple() {
        QImage img(128, 128, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.translate(64, 64);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 110, 130, 210), 4.0f));
        p.drawEllipse(QPointF(0, 0), 54.0f, 54.0f);
        return img;
    }

    QImage bakeRingHalf(bool horizontal, bool frontHalf) {
        QImage img(64, 64, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.translate(32, 32);
        QRectF er = horizontal ? QRectF(-23, -9, 46, 18) : QRectF(-9, -23, 18, 46);
        int startDeg = horizontal ? (frontHalf ? 180 : 0) : (frontHalf ? -90 : 90);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 190, 0, 70), 11.0f, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(er, startDeg * 16, 180 * 16);
        p.setPen(QPen(QColor(255, 212, 30, 255), 5.5f, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(er, startDeg * 16, 180 * 16);
        p.setPen(QPen(QColor(255, 250, 180, 255), 2.0f, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(er.adjusted(1.5, 1.5, -1.5, -1.5), startDeg * 16, 180 * 16);
        return img;
    }

    QImage bakeBallSprite(float r, bool withHalo) {
        int sz = static_cast<int>(std::ceil((r + 10.0f) * 2.0f));
        QImage img(sz, sz, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        float c = sz * 0.5f;
        p.translate(c, c);
        if (withHalo) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 45, 65, 60));
            p.drawEllipse(QPointF(0, 0), r + 6.5f, r + 6.5f);
        }
        QRadialGradient rg(-r * 0.32f, -r * 0.35f, r * 1.35f);
        rg.setColorAt(0.0, QColor("#FF8A94"));
        rg.setColorAt(0.32, QColor("#F0182C"));
        rg.setColorAt(0.78, QColor("#A80818"));
        rg.setColorAt(1.0, QColor("#56020A"));
        p.setBrush(rg);
        p.setPen(QPen(QColor("#380308"), 1.8f));
        p.drawEllipse(QPointF(0, 0), r, r);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 195));
        p.drawEllipse(QPointF(-r * 0.34f, -r * 0.36f), r * 0.24f, r * 0.16f);
        return img;
    }

    QImage bakePatrolSprite() {
        QImage img(56, 56, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.translate(28, 28);
        p.setBrush(QColor("#FFB703"));
        p.setPen(QPen(QColor("#4A1000"), 1.5f));
        for (int i = 0; i < 8; ++i) {
            p.save();
            p.rotate(i * 45.0f);
            QPolygonF sp;
            sp << QPointF(0, -23) << QPointF(-4.5f, -13) << QPointF(4.5f, -13);
            p.drawPolygon(sp);
            p.restore();
        }
        p.setBrush(QColor("#8C1024"));
        p.setPen(QPen(QColor("#FF4D6D"), 2.2f));
        p.drawEllipse(QPointF(0, 0), 15, 15);
        p.setBrush(QColor("#FFF066"));
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(-5, -2), 3.2f, 3.8f);
        p.drawEllipse(QPointF(5, -2), 3.2f, 3.8f);
        return img;
    }

    template <typename Fn>
    QImage bakeTileSprite(Fn drawFn) {
        QImage img(static_cast<int>(kTile), static_cast<int>(kTile), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        drawFn(p);
        return img;
    }

    void rebuildCaches() {
        m_cachesDirty = false;
        // 1. Pre-bake classic sky background at half-res (640x384 -> 4x less GPU bandwidth, soft gradient!)
        // AMOLED night mode uses hardware glClear(0,0,0,1) directly (ZERO full-screen texture overdraw!).
        if (m_classicTheme) {
            m_bgCache = QImage(640, 384, QImage::Format_ARGB32_Premultiplied);
            QPainter bp(&m_bgCache);
            bp.setRenderHint(QPainter::Antialiasing, true);
            QLinearGradient sky(0, 0, 0, 384);
            sky.setColorAt(0.0, QColor("#5DBBFF"));
            sky.setColorAt(0.65, QColor("#98D8FF"));
            sky.setColorAt(1.0, QColor("#BCE7FF"));
            bp.fillRect(m_bgCache.rect(), sky);
            bp.setPen(Qt::NoPen);
            bp.setBrush(QColor(255, 255, 255, 165));
            for (int i = 0; i < 6; ++i) {
                float cx = 70.0f + i * 110.0f;
                float cy = 58.0f + (i % 3) * 42.0f;
                bp.drawEllipse(QPointF(cx, cy), 31, 13);
                bp.drawEllipse(QPointF(cx - 17, cy + 4), 19, 10);
                bp.drawEllipse(QPointF(cx + 19, cy + 4), 21, 10);
            }
        } else {
            m_bgCache = QImage();
        }

        // 2. Pre-bake crisp antialiased game sprites into GPU-cacheable QImages!
        m_ringVBack  = bakeRingHalf(false, false);
        m_ringVFront = bakeRingHalf(false, true);
        m_ringHBack  = bakeRingHalf(true, false);
        m_ringHFront = bakeRingHalf(true, true);
        m_ballSmallImg = bakeBallSprite(kSmallR, !m_classicTheme);
        m_ballBigImg   = bakeBallSprite(kBigR, !m_classicTheme);
        m_patrolImg    = bakePatrolSprite();
        m_rubberImg    = bakeTileSprite([this](QPainter &p) { drawRubberPad(p, 0, 0); });
        m_pumpInImg    = bakeTileSprite([this](QPainter &p) { drawPump(p, 0, 0, true); });
        m_pumpOutImg   = bakeTileSprite([this](QPainter &p) { drawPump(p, 0, 0, false); });

        m_cpOffImg = bakeTileSprite([](QPainter &p) {
            QPolygonF d;
            d << QPointF(24, 6) << QPointF(37, 24) << QPointF(24, 42) << QPointF(11, 24);
            p.setBrush(QColor("#6E7B92"));
            p.setPen(QPen(QColor("#B8C4D8"), 2.2f));
            p.drawPolygon(d);
        });
        m_cpOnImg = bakeTileSprite([](QPainter &p) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 229, 255, 65));
            p.drawEllipse(QPointF(24, 24), 22, 22);
            QPolygonF d;
            d << QPointF(24, 6) << QPointF(37, 24) << QPointF(24, 42) << QPointF(11, 24);
            p.setBrush(QColor("#00E5FF"));
            p.setPen(QPen(QColor("#E0FFFF"), 2.2f));
            p.drawPolygon(d);
        });

        m_joyKnobIdleImg = bakeJoystickKnob(false);
        m_joyKnobActImg  = bakeJoystickKnob(true);
        m_jumpRippleImg  = bakeJumpRipple();

        // 3. Pre-bake static level layer into <=1024px wide strips (bricks, slopes, spikes)
        int lw = std::max(1, m_cols * static_cast<int>(kTile));
        int lh = std::max(1, m_rows * static_cast<int>(kTile));
        m_levelStrips.clear();
        for (int x0 = 0; x0 < lw; x0 += 1024) {
            int sw = std::min(1024, lw - x0);
            QImage strip(sw, lh, QImage::Format_ARGB32_Premultiplied);
            strip.fill(Qt::transparent);
            QPainter lp(&strip);
            lp.setRenderHint(QPainter::Antialiasing, true);
            lp.translate(-x0, 0);
            int c0 = std::max(0, x0 / static_cast<int>(kTile) - 1);
            int c1 = std::min(m_cols - 1, (x0 + sw) / static_cast<int>(kTile) + 1);
            for (int r = 0; r < m_rows; ++r) {
                for (int c = c0; c <= c1; ++c) {
                    char ch = m_grid[r][c];
                    float x = c * kTile;
                    float y = r * kTile;
                    switch (ch) {
                    case '#': drawBrick(lp, x, y); break;
                    case '/':
                    case '\\':
                    case '(':
                    case ')': drawSlope(lp, x, y, ch); break;
                    case '^':
                    case 'v':
                    case '<':
                    case '>': drawSpike(lp, x, y, ch); break;
                    default: break;
                    }
                }
            }
            m_levelStrips.push_back(std::move(strip));
        }
    }

    /* ================= Rendering ================= */
    void drawBackground(QPainter &p) {
        if (m_classicTheme && !m_bgCache.isNull()) {
            p.drawImage(QRectF(0, 0, kLW, kLH), m_bgCache);
        } else {
            // Screen is already hardware-cleared to pure #000000 AMOLED black by glClear()!
            for (const auto &st : m_stars) {
                float sx = std::fmod(st.x - m_camX * 0.08f + kLW * 4.0f, kLW);
                int a = 55 + static_cast<int>(55.0f * (0.5f + 0.5f * std::sin(m_time * st.speed + st.phase)));
                p.fillRect(QRectF(sx, st.y, st.size * 1.4f, st.size * 1.4f), QColor(150, 220, 255, a));
            }
        }
    }

    void drawBrick(QPainter &p, float x, float y) {
        QColor base = m_classicTheme ? QColor("#C63D23") : QColor("#9E2525");
        QColor hi   = m_classicTheme ? QColor("#E86A4D") : QColor("#D94A40");
        QColor lo   = m_classicTheme ? QColor("#7E1E10") : QColor("#521014");
        QColor mort = m_classicTheme ? QColor("#F0D0B8") : QColor("#1A080A");

        p.fillRect(QRectF(x, y, kTile, kTile), base);
        // Top & left bevel highlight
        p.fillRect(QRectF(x, y, kTile, 3), hi);
        p.fillRect(QRectF(x, y, 3, kTile), hi);
        // Bottom & right shadow
        p.fillRect(QRectF(x, y + kTile - 3, kTile, 3), lo);
        p.fillRect(QRectF(x + kTile - 3, y, 3, kTile), lo);
        // Classic brick mortar pattern (ALWAYS NoBrush before drawRect!)
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(mort, 2.0f));
        p.drawLine(QPointF(x, y + kTile * 0.5f), QPointF(x + kTile, y + kTile * 0.5f));
        p.drawLine(QPointF(x + kTile * 0.5f, y), QPointF(x + kTile * 0.5f, y + kTile * 0.5f));
        p.drawLine(QPointF(x + kTile * 0.25f, y + kTile * 0.5f), QPointF(x + kTile * 0.25f, y + kTile));
        p.drawLine(QPointF(x + kTile * 0.75f, y + kTile * 0.5f), QPointF(x + kTile * 0.75f, y + kTile));
        p.drawRect(QRectF(x + 0.5f, y + 0.5f, kTile - 1.0f, kTile - 1.0f));
    }

    void drawSlope(QPainter &p, float x, float y, char ch) {
        QPolygonF poly;
        if (ch == '/') {
            poly << QPointF(x + kTile, y) << QPointF(x, y + kTile) << QPointF(x + kTile, y + kTile);
        } else if (ch == '\\') {
            poly << QPointF(x, y) << QPointF(x, y + kTile) << QPointF(x + kTile, y + kTile);
        } else if (ch == '(') {
            poly << QPointF(x, y) << QPointF(x + kTile, y) << QPointF(x + kTile, y + kTile);
        } else {
            poly << QPointF(x, y) << QPointF(x + kTile, y) << QPointF(x, y + kTile);
        }
        QColor base = m_classicTheme ? QColor("#C63D23") : QColor("#9E2525");
        QColor edge = m_classicTheme ? QColor("#F28868") : QColor("#EB6254");
        p.setBrush(base);
        p.setPen(QPen(edge, 2.2f));
        p.drawPolygon(poly);
    }

    void drawRubberPad(QPainter &p, float x, float y) {
        float pulse = m_padPulse * 2.5f;
        QLinearGradient g(x, y, x, y + kTile);
        g.setColorAt(0.0, QColor("#00D4FF"));
        g.setColorAt(0.28, QColor("#0082C8"));
        g.setColorAt(1.0, QColor("#083358"));
        p.setPen(QPen(QColor("#66E8FF"), 2.0f));
        p.setBrush(g);
        p.drawRoundedRect(QRectF(x + 1, y + 1 + pulse, kTile - 2, kTile - 2 - pulse), 6, 6);
        // Upward chevron arrows indicating high bounce
        p.setPen(QPen(QColor("#D8F8FF"), 2.4f, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        float cx = x + kTile * 0.5f;
        for (int i = 0; i < 2; ++i) {
            float cy = y + 16.0f + i * 13.0f + pulse;
            p.drawLine(QPointF(cx - 10, cy + 5), QPointF(cx, cy - 3));
            p.drawLine(QPointF(cx, cy - 3), QPointF(cx + 10, cy + 5));
        }
    }

    void drawSpike(QPainter &p, float x, float y, char ch) {
        QPolygonF tri;
        if (ch == '^') {
            tri << QPointF(x + kTile * 0.5f, y + 4) << QPointF(x + 6, y + kTile - 1) << QPointF(x + kTile - 6, y + kTile - 1);
        } else if (ch == 'v') {
            tri << QPointF(x + kTile * 0.5f, y + kTile - 4) << QPointF(x + 6, y + 1) << QPointF(x + kTile - 6, y + 1);
        } else if (ch == '<') {
            tri << QPointF(x + 4, y + kTile * 0.5f) << QPointF(x + kTile - 1, y + 6) << QPointF(x + kTile - 1, y + kTile - 6);
        } else {
            tri << QPointF(x + kTile - 4, y + kTile * 0.5f) << QPointF(x + 1, y + 6) << QPointF(x + 1, y + kTile - 6);
        }
        // Iconic Nokia red/white striped spike
        QLinearGradient sg(x, y, x + kTile, y + kTile);
        sg.setColorAt(0.0, QColor("#FFFFFF"));
        sg.setColorAt(0.45, QColor("#FF3B4E"));
        sg.setColorAt(0.70, QColor("#FFFFFF"));
        sg.setColorAt(1.0, QColor("#C81428"));
        p.setBrush(sg);
        p.setPen(QPen(QColor("#2A080C"), 1.8f));
        p.drawPolygon(tri);

        // Metallic base bar
        p.setBrush(QColor("#525D70"));
        p.setPen(Qt::NoPen);
        if (ch == '^') p.drawRect(QRectF(x + 4, y + kTile - 6, kTile - 8, 6));
        else if (ch == 'v') p.drawRect(QRectF(x + 4, y, kTile - 8, 6));
    }

    void drawPump(QPainter &p, float x, float y, bool inflate) {
        float pulse = 0.5f + 0.5f * std::sin(m_time * 5.0f);
        QColor rim = inflate ? QColor("#00E5FF") : QColor("#FFB703");
        QColor bg  = inflate ? QColor(0, 65, 95, 220) : QColor(85, 50, 8, 220);
        p.setBrush(bg);
        p.setPen(QPen(rim, 2.5f));
        p.drawRoundedRect(QRectF(x + 5, y + 5, kTile - 10, kTile - 10), 10, 10);

        // Subtle pulse halo
        QColor halo = rim;
        halo.setAlpha(static_cast<int>(45 + pulse * 65));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(halo, 2.0f));
        p.drawRoundedRect(QRectF(x + 1, y + 1, kTile - 2, kTile - 2), 12, 12);

        // + or - glyph
        p.setPen(QPen(Qt::white, 4.0f, Qt::SolidLine, Qt::RoundCap));
        float cx = x + kTile * 0.5f, cy = y + kTile * 0.5f;
        p.drawLine(QPointF(cx - 10, cy), QPointF(cx + 10, cy));
        if (inflate) {
            p.drawLine(QPointF(cx, cy - 10), QPointF(cx, cy + 10));
        }
    }

    void drawGate(QPainter &p, float x, float y) {
        bool open = (m_gateOpen >= 0.85f);
        QColor frame = open ? QColor("#00E676") : QColor("#D4A017");
        QColor inner = open ? QColor(0, 230, 118, 85 + static_cast<int>(45 * std::sin(m_time * 6.0f)))
                            : QColor(50, 34, 12, 230);
        p.fillRect(QRectF(x + 2, y, kTile - 4, kTile), inner);

        // Sliding vertical bars retract outward as gate opens
        if (m_gateOpen < 0.98f) {
            float closedFrac = 1.0f - m_gateOpen;
            p.setPen(QPen(QColor("#F0C040"), 4.0f));
            for (int i = 1; i <= 3; ++i) {
                float bx = x + (kTile * i) / 4.0f;
                p.drawLine(QPointF(bx, y), QPointF(bx, y + kTile * closedFrac));
            }
        } else {
            // Glowing chevron portal
            p.setPen(QPen(QColor("#A8FFD0"), 3.0f, Qt::SolidLine, Qt::RoundCap));
            float cx = x + kTile * 0.5f, cy = y + kTile * 0.5f;
            p.drawLine(QPointF(cx - 8, cy - 8), QPointF(cx + 4, cy));
            p.drawLine(QPointF(cx + 4, cy), QPointF(cx - 8, cy + 8));
        }
        p.setPen(QPen(frame, 3.0f));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(x + 2, y + 1, kTile - 4, kTile - 2));
    }

    void drawDynamicTiles(QPainter &p, bool waterOverlayPass) {
        int c0 = std::max(0, static_cast<int>(std::floor(m_camX / kTile)) - 1);
        int c1 = std::min(m_cols - 1, static_cast<int>(std::ceil((m_camX + kLW) / kTile)) + 1);
        int r0 = std::max(0, static_cast<int>(std::floor(m_camY / kTile)) - 1);
        int r1 = std::min(m_rows - 1, static_cast<int>(std::ceil((m_camY + kLH) / kTile)) + 1);

        for (int r = r0; r <= r1; ++r) {
            for (int c = c0; c <= c1; ++c) {
                char ch = m_grid[r][c];
                float x = c * kTile;
                float y = r * kTile;

                if (waterOverlayPass) {
                    if (ch == '~') {
                        QColor wcol = m_classicTheme ? QColor(20, 120, 235, 118) : QColor(0, 178, 255, 92);
                        p.fillRect(QRectF(x, y, kTile, kTile), wcol);
                        // Crisp fast animated wave crest on top water row (no path tessellation)
                        if (r > 0 && m_grid[r - 1][c] != '~') {
                            float wy = y + 2.5f + std::sin(m_time * 5.0f + c * 1.1f) * 2.0f;
                            p.fillRect(QRectF(x, wy, kTile, 3.5f), QColor(150, 240, 255, 225));
                        }
                    }
                    continue;
                }

                switch (ch) {
                case 'B': p.drawImage(QPointF(x, y + m_padPulse * 2.5f), m_rubberImg); break;
                case '+': p.drawImage(QPointF(x, y), m_pumpInImg); break;
                case '-': p.drawImage(QPointF(x, y), m_pumpOutImg); break;
                case 'E': drawGate(p, x, y); break;
                case 'G': {
                    float bob = std::sin(m_time * 4.5f) * 4.0f;
                    p.fillRect(QRectF(x + 9, y + 9 + bob, 30, 30), QColor(145, 70, 255, 210));
                    p.setBrush(Qt::NoBrush);
                    p.setPen(QPen(QColor("#E0C3FF"), 2.0f));
                    p.drawRect(QRectF(x + 9, y + 9 + bob, 30, 30));
                    p.setPen(Qt::white);
                    p.setFont(QFont("Sans", 13, QFont::Bold));
                    p.drawText(QRectF(x, y + bob, kTile, kTile), Qt::AlignCenter, "G");
                    break;
                }
                default: break;
                }
            }
        }
    }

    void drawRings(QPainter &p, bool frontHalf) {
        for (const auto &rg : m_rings) {
            if (rg.collected && rg.collectAnim >= 1.0f) continue;
            float cx = (rg.col + 0.5f) * kTile;
            float cy = (rg.row + 0.5f) * kTile;
            if (cx < m_camX - 60 || cx > m_camX + kLW + 60) continue;

            const QImage &img = rg.horizontal
                ? (frontHalf ? m_ringHFront : m_ringHBack)
                : (frontHalf ? m_ringVFront : m_ringVBack);

            if (!rg.collected) {
                p.drawImage(QPointF(cx - 32.0f, cy - 32.0f), img);
            } else {
                p.save();
                p.setOpacity(1.0f - rg.collectAnim);
                float sc = 1.0f + rg.collectAnim * 0.55f;
                p.translate(cx, cy);
                p.scale(sc, sc);
                p.drawImage(QPointF(-32.0f, -32.0f), img);
                p.restore();
            }
        }
    }

    void drawCheckpoints(QPainter &p) {
        for (const auto &cp : m_checkpoints) {
            float x = cp.col * kTile;
            float y = cp.row * kTile + std::sin(m_time * 3.5f + cp.col) * 3.5f;
            if (x < m_camX - 60 || x > m_camX + kLW + 60) continue;
            p.drawImage(QPointF(x, y), cp.active ? m_cpOnImg : m_cpOffImg);
        }
    }

    void drawPatrols(QPainter &p) {
        for (const auto &ph : m_patrols) {
            if (ph.x < m_camX - 60 || ph.x > m_camX + kLW + 60) continue;
            p.save();
            p.translate(ph.x, ph.y);
            p.rotate(ph.spin * 57.2958f);
            p.drawImage(QPointF(-28.0f, -28.0f), m_patrolImg);
            p.restore();
        }
    }

    void drawBall(QPainter &p) {
        const QImage &img = m_isBig ? m_ballBigImg : m_ballSmallImg;
        const float baseR = m_isBig ? kBigR : kSmallR;
        const float rScale = m_renderR / baseR;

        p.save();
        p.translate(m_bx, m_by);
        p.scale(m_squashX * rScale, m_squashY * rScale);
        p.drawImage(QPointF(-img.width() * 0.5f, -img.height() * 0.5f), img);

        // Rotating rubber dot indicator (pure fast quad, zero clipping/stencil!)
        float rad = baseR * 0.52f;
        float dx = std::cos(m_ballAngle) * rad;
        float dy = std::sin(m_ballAngle) * rad;
        p.fillRect(QRectF(dx - 3.5f, dy - 3.5f, 7.0f, 7.0f), QColor(255, 215, 220, 145));
        p.fillRect(QRectF(-dx - 3.0f, -dy - 3.0f, 6.0f, 6.0f), QColor(255, 215, 220, 110));
        p.restore();
    }

    void drawParticles(QPainter &p) {
        for (const auto &pt : m_particles) {
            float t = clampf(pt.life / pt.maxLife, 0.0f, 1.0f);
            QColor c = pt.color;
            c.setAlpha(static_cast<int>(t * 255.0f));
            float sz = pt.size * (0.4f + 0.6f * t);
            p.fillRect(QRectF(pt.x - sz, pt.y - sz, sz * 2.0f, sz * 2.0f), c);
        }
    }

    void drawHud(QPainter &p) {
        // Sleek floating top bar (pure crisp quads — zero GL stencil cost!)
        QRectF bar(12, 8, 814, 54);
        p.fillRect(bar, m_classicTheme ? QColor(12, 26, 48, 210) : QColor(6, 10, 18, 225));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(40, 66, 98, 220), 1.5f));
        p.drawRect(bar);

        const auto &lv = getBounceLevels()[m_currentLevel];

        // Lives (mini red ball icons)
        for (int i = 0; i < 3; ++i) {
            if (i < m_lives) {
                p.drawImage(QRectF(23 + i * 26, 24, 22, 22), m_ballSmallImg);
            } else {
                p.fillRect(QRectF(26 + i * 26, 27, 16, 16), QColor("#2D3545"));
            }
        }

        // Rings progress
        p.setFont(QFont("Sans", 15, QFont::Bold));
        bool allRings = (m_ringsCollected >= static_cast<int>(m_rings.size()));
        p.setPen(allRings ? QColor("#00FF87") : QColor("#FFD60A"));
        p.drawText(QRectF(112, 12, 124, 46), Qt::AlignVCenter | Qt::AlignLeft,
                   QString("◎ %1/%2").arg(m_ringsCollected).arg(m_rings.size()));

        // Score
        p.setPen(QColor("#E8F0FF"));
        p.drawText(QRectF(232, 12, 134, 46), Qt::AlignVCenter | Qt::AlignLeft,
                   QString("%1 分").arg(m_score));

        // Level title
        p.setPen(QColor("#7CE4FF"));
        p.drawText(QRectF(366, 12, 260, 46), Qt::AlignVCenter | Qt::AlignLeft, lv.name);

        // Ball state badge + live FPS
        QString badge = m_lowGravTimer > 0.0f
            ? QString("低重力 %1s").arg(static_cast<int>(std::ceil(m_lowGravTimer)))
            : (m_isBig ? "大球·浮水" : "小球");
        p.setPen(m_isBig ? QColor("#00E5FF") : QColor("#B4C0D4"));
        p.setFont(QFont("Sans", 13, QFont::Bold));
        p.drawText(QRectF(626, 12, 108, 46), Qt::AlignVCenter | Qt::AlignRight, badge);

        p.setPen(QColor("#6CFF9E"));
        p.drawText(QRectF(738, 12, 78, 46), Qt::AlignVCenter | Qt::AlignRight,
                   QString("%1fps").arg(static_cast<int>(std::round(m_fps))));

        // Top-right action buttons (pure fast quads!)
        auto drawPill = [&](const QRectF &r, const QString &txt, const QColor &bg, const QColor &bd, const QColor &fg) {
            p.fillRect(r, bg);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(bd, 2.0f));
            p.drawRect(r);
            p.setPen(fg);
            p.setFont(QFont("Sans", 13, QFont::Bold));
            p.drawText(r, Qt::AlignCenter, txt);
        };
        drawPill(btnThemeRect(), m_classicTheme ? "暗夜版" : "经典蓝",
                 QColor(14, 24, 40, 230), QColor("#00AEEF"), QColor("#C4F0FF"));
        drawPill(btnAudioRect(), m_audio.isMuted() ? "静音" : "音效",
                 QColor(14, 24, 40, 230), m_audio.isMuted() ? QColor("#667084") : QColor("#00D26A"),
                 m_audio.isMuted() ? QColor("#9AA6B8") : QColor("#B8FFD6"));
        drawPill(btnLevelsRect(), "选关", QColor(14, 24, 40, 230), QColor("#F0A30A"), QColor("#FFE7A8"));
        drawPill(btnResetRect(),  "重来", QColor(14, 24, 40, 230), QColor("#9B6DFF"), QColor("#E4D4FF"));
        drawPill(btnExitRect(),   "退出", QColor(42, 10, 18, 235), QColor("#FF3B5C"), QColor("#FFD0DA"));
    }

    void drawTouchControls(QPainter &p) {
        if (m_overlay != OverlayMode::None) return;

        // 1. Minimal floating thumb dot on left half — ONLY visible under user's finger (no outer disc!)
        if (m_joyActive) {
            const QImage &knob = (m_touchLeft || m_touchRight) ? m_joyKnobActImg : m_joyKnobIdleImg;
            p.drawImage(QPointF(m_joyCur.x() - knob.width() * 0.5f,
                                m_joyCur.y() - knob.height() * 0.5f), knob);
        }

        // 2. Subtle expanding ripple where user tapped right half to jump
        if (m_jumpRippleTimer > 0.0f) {
            float u = 1.0f - (m_jumpRippleTimer / 0.18f);
            float sz = 52.0f + u * 72.0f;
            p.save();
            p.setOpacity(clampf(1.0f - u, 0.0f, 1.0f) * 0.78f);
            p.drawImage(QRectF(m_jumpRipplePos.x() - sz * 0.5f, m_jumpRipplePos.y() - sz * 0.5f, sz, sz), m_jumpRippleImg);
            p.restore();
        }
    }

    void drawHintBanner(QPainter &p) {
        float alpha = clampf(m_hintTimer / 0.8f, 0.0f, 1.0f);
        int a = static_cast<int>(alpha * 220.0f);
        QRectF box(240, 74, 800, 44);
        p.fillRect(box, QColor(8, 16, 28, a));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 180, 255, a), 1.8f));
        p.drawRect(box);
        p.setPen(QColor(225, 245, 255, static_cast<int>(alpha * 255.0f)));
        p.setFont(QFont("Sans", 15, QFont::Bold));
        p.drawText(box, Qt::AlignCenter, getBounceLevels()[m_currentLevel].hint);
    }

    // Also replace drawRoundedRect in drawModalOverlay with crisp fillRect+drawRect (zero stencil artifacts!)
    void drawModalBox(QPainter &p, const QRectF &r, const QColor &bg, const QColor &bd, float bw = 2.4f) {
        p.fillRect(r, bg);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(bd, bw));
        p.drawRect(r);
    }

    void drawModalOverlay(QPainter &p) {
        p.fillRect(QRectF(0, 0, kLW, kLH), QColor(0, 0, 0, 195));

        if (m_overlay == OverlayMode::LevelSelect) {
            QRectF panel(100, 82, 1080, 616);
            drawModalBox(p, panel, QColor("#090D16"), QColor("#00AEEF"), 2.6f);

            p.setPen(Qt::white);
            p.setFont(QFont("Sans", 22, QFont::Bold));
            p.drawText(QRectF(100, 100, 1080, 56), Qt::AlignCenter, "诺基亚 Bounce 经典小红球 · 选择关卡");

            const auto &levels = getBounceLevels();
            for (int i = 0; i < static_cast<int>(levels.size()); ++i) {
                int col = i % 5;
                int row = i / 5;
                QRectF card(140 + col * 204, 186 + row * 194, 186, 172);
                bool cur = (i == m_currentLevel);
                bool clr = m_cleared[i];
                drawModalBox(p, card,
                             cur ? QColor("#11263C") : (clr ? QColor("#0B2016") : QColor("#101520")),
                             cur ? QColor("#00D8FF") : (clr ? QColor("#00D26A") : QColor("#28344A")),
                             cur ? 3.0f : 1.8f);

                p.setPen(clr ? QColor("#52FF9C") : QColor("#7CE4FF"));
                p.setFont(QFont("Sans", 26, QFont::Bold));
                p.drawText(QRectF(card.x(), card.y() + 14, card.width(), 44), Qt::AlignCenter,
                           QString("第 %1 关").arg(i + 1));

                QString shortName = QString::fromUtf8(levels[i].name).section("· ", 1);
                p.setPen(Qt::white);
                p.setFont(QFont("Sans", 13, QFont::Bold));
                p.drawText(QRectF(card.x() + 6, card.y() + 66, card.width() - 12, 40), Qt::AlignCenter, shortName);

                p.setPen(clr ? QColor("#FFD60A") : QColor("#7D8AA0"));
                p.setFont(QFont("Sans", 13));
                p.drawText(QRectF(card.x() + 8, card.y() + 114, card.width() - 16, 42), Qt::AlignCenter,
                           clr ? QString("★ 已通关\n最高 %1 分").arg(m_bestScores[i]) : "点击开始挑战");
            }

            QRectF closeBtn(540, 610, 200, 66);
            drawModalBox(p, closeBtn, QColor("#1A2233"), QColor("#4E6080"), 2.0f);
            p.setPen(Qt::white);
            p.setFont(QFont("Sans", 18, QFont::Bold));
            p.drawText(closeBtn, Qt::AlignCenter, "返回游戏");
            return;
        }

        // StageClear / GameOver / AllCleared modal
        QRectF box(320, 176, 640, 408);
        bool win = (m_overlay == OverlayMode::StageClear || m_overlay == OverlayMode::AllCleared);
        drawModalBox(p, box, QColor("#090E18"), win ? QColor("#00E676") : QColor("#FF3B5C"), 3.0f);

        p.setPen(win ? QColor("#5EFFA8") : QColor("#FF6B81"));
        p.setFont(QFont("Sans", 34, QFont::Bold));
        QString title = (m_overlay == OverlayMode::AllCleared)
            ? "★ 全 10 关制霸通关！★"
            : (win ? "★ 关卡通过！" : "小红球被扎破啦！");
        p.drawText(QRectF(340, 210, 600, 66), Qt::AlignCenter, title);

        p.setPen(QColor("#DCE8FA"));
        p.setFont(QFont("Sans", 20, QFont::Bold));
        QString sub = win
            ? QString("%1\n本关得分：%2  |  用时：%3 秒")
                  .arg(getBounceLevels()[m_currentLevel].name)
                  .arg(m_lastStageScore)
                  .arg(QString::number(m_levelTime, 'f', 1))
            : QString("%1\n已收集金环 %2/%3，再接再厉！")
                  .arg(getBounceLevels()[m_currentLevel].name)
                  .arg(m_ringsCollected).arg(m_rings.size());
        p.drawText(QRectF(350, 294, 580, 120), Qt::AlignCenter, sub);

        auto drawBtn = [&](const QRectF &r, const QString &txt, const QColor &bg, const QColor &bd) {
            drawModalBox(p, r, bg, bd, 2.4f);
            p.setPen(Qt::white);
            p.setFont(QFont("Sans", 20, QFont::Bold));
            p.drawText(r, Qt::AlignCenter, txt);
        };
        if (m_overlay == OverlayMode::StageClear) {
            drawBtn(QRectF(370, 468, 250, 74), "重玩本关",   QColor("#141E30"), QColor("#4A6084"));
            drawBtn(QRectF(660, 468, 250, 74), "下一关 ▶",  QColor("#007D42"), QColor("#00E676"));
        } else {
            drawBtn(QRectF(370, 468, 250, 74), "选择关卡",   QColor("#141E30"), QColor("#F0A30A"));
            drawBtn(QRectF(660, 468, 250, 74),
                    m_overlay == OverlayMode::AllCleared ? "从头再玩 ▶" : "重新挑战 ▶",
                    QColor("#9E1432"), QColor("#FF4D6D"));
        }
    }

    BounceAudio m_audio;
    QTimer *m_timer = nullptr;
    QElapsedTimer m_elapsed;
    QElapsedTimer m_fpsTimer;
    int m_fpsFrames = 0;
    float m_fps = 60.0f;
    float m_time = 0.0f;

    // Level & world state
    int m_currentLevel = 0;
    std::vector<std::string> m_grid;
    int m_rows = 0, m_cols = 0;
    std::vector<RingItem> m_rings;
    std::vector<CheckpointItem> m_checkpoints;
    std::vector<PatrolHazard> m_patrols;
    std::vector<Particle> m_particles;
    std::vector<Star> m_stars;

    // Ball state
    float m_bx = 0.0f, m_by = 0.0f;
    float m_vx = 0.0f, m_vy = 0.0f;
    float m_spawnX = 0.0f, m_spawnY = 0.0f;
    bool m_spawnBig = false;
    bool m_isBig = false;
    float m_renderR = kSmallR;
    float m_ballAngle = 0.0f;
    float m_squashX = 1.0f, m_squashY = 1.0f;
    bool m_grounded = false;
    bool m_inWater = false;
    float m_coyote = 0.0f;
    float m_jumpBuffer = 0.0f;
    float m_lowGravTimer = 0.0f;
    float m_padPulse = 0.0f;

    // Game progress
    int m_lives = 3;
    int m_score = 0;
    int m_lastStageScore = 0;
    int m_ringsCollected = 0;
    float m_gateOpen = 0.0f;
    bool m_gateAnnounced = false;
    bool m_dead = false;
    float m_deadTimer = 0.0f;
    float m_shakeTimer = 0.0f;
    float m_hintTimer = 0.0f;
    float m_levelTime = 0.0f;

    // Camera
    float m_camX = 0.0f, m_camY = 0.0f;

    // Theme, GPU sprite caches & persistence
    bool m_classicTheme = false;
    bool m_cachesDirty = true;
    QImage m_bgCache;
    std::vector<QImage> m_levelStrips;
    QImage m_ringVBack, m_ringVFront, m_ringHBack, m_ringHFront;
    QImage m_ballSmallImg, m_ballBigImg, m_patrolImg;
    QImage m_rubberImg, m_pumpInImg, m_pumpOutImg, m_cpOffImg, m_cpOnImg;
    QImage m_joyKnobIdleImg, m_joyKnobActImg, m_jumpRippleImg;
    std::vector<int> m_bestScores;
    std::vector<bool> m_cleared;
    OverlayMode m_overlay = OverlayMode::None;

    // Input state
    bool m_touchLeft = false, m_touchRight = false, m_touchJump = false;
    bool m_keyLeft = false, m_keyRight = false, m_keyJump = false;
    bool m_mouseDown = false;
    bool m_joyActive = false;
    int m_joyFingerId = -1;
    QPointF m_joyOrigin, m_joyCur;
    QPointF m_jumpRipplePos;
    float m_jumpRippleTimer = 0.0f;
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "wayland");

    // Request OpenGL ES 2.0 + 8-bit stencil for Adreno 225 (FD220) hardware acceleration
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGLES);
    fmt.setVersion(2, 0);
    fmt.setStencilBufferSize(8);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QGuiApplication app(argc, argv);
    app.setApplicationName("lumia-bounce");
    QGuiApplication::setDesktopFileName("lumia-bounce");

    int lv = 0;
    int themeOv = -1;
    bool openSel = false;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == "--level" && i + 1 < args.size()) lv = args[++i].toInt();
        else if (args[i] == "--classic") themeOv = 1;
        else if (args[i] == "--amoled") themeOv = 0;
        else if (args[i] == "--select") openSel = true;
    }

    BounceWindow w;
    w.applyLaunchOptions(lv, themeOv, openSel);
    w.showFullScreen();
    return app.exec();
}

#include "main.moc"
