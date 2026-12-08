// Nokia Bounce Tales (2008) — Native C++17 / Qt6 OpenGL ES 2.0 HD Remaster
// Target: Nokia Lumia 1020 (Adreno 225 FD220 GLES 2.0, Debian 13 armhf, 1280x768 HD) & Linux Desktop.

#include "bt_game.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QOpenGLFunctions>
#include <QOpenGLWindow>
#include <QSurfaceFormat>
#include <QTimer>
#include <QTouchEvent>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

std::string findPackDir(const std::string &explicitDir) {
    std::vector<std::string> candidates;
    if (!explicitDir.empty()) candidates.push_back(explicitDir);
    if (const char *env = std::getenv("BOUNCETALES_PACK_DIR")) {
        if (env[0]) candidates.push_back(env);
    }
    candidates.push_back("/srv/media/games/bouncetales");
    candidates.push_back("./build-linux/bouncetales/hd-pack");
    candidates.push_back("./hd-pack");
    candidates.push_back("/usr/share/lumia-bouncetales");

    for (const auto &c : candidates) {
        if (QFileInfo::exists(QString::fromStdString(c + "/raw/a")) ||
            QFileInfo::exists(QString::fromStdString(c + "/a"))) {
            return c;
        }
    }
    return explicitDir.empty() ? std::string("/srv/media/games/bouncetales") : explicitDir;
}

int qtKeyToBtKey(int qtKey) {
    switch (qtKey) {
        case Qt::Key_Left:
        case Qt::Key_A:         return bt::KeyCode::LEFT;
        case Qt::Key_Right:
        case Qt::Key_D:         return bt::KeyCode::RIGHT;
        case Qt::Key_Up:
        case Qt::Key_W:         return bt::KeyCode::UP;
        case Qt::Key_Down:
        case Qt::Key_S:         return bt::KeyCode::DOWN;
        case Qt::Key_Space:
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_J:
        case Qt::Key_Z:         return bt::KeyCode::SOFTKEY_MIDDLE;
        case Qt::Key_Escape:
        case Qt::Key_Backspace: return bt::KeyCode::SOFTKEY_RIGHT;
        case Qt::Key_Tab:
        case Qt::Key_F:
        case Qt::Key_X:
        case Qt::Key_Asterisk:
        case Qt::Key_Shift:     return bt::KeyCode::STAR;
        case Qt::Key_0:         return bt::KeyCode::NUM0;
        case Qt::Key_1:         return bt::KeyCode::NUM1;
        case Qt::Key_2:         return bt::KeyCode::NUM2;
        case Qt::Key_3:         return bt::KeyCode::NUM3;
        case Qt::Key_4:         return bt::KeyCode::NUM4;
        case Qt::Key_5:         return bt::KeyCode::NUM5;
        case Qt::Key_6:         return bt::KeyCode::NUM6;
        case Qt::Key_7:         return bt::KeyCode::NUM7;
        case Qt::Key_8:         return bt::KeyCode::NUM8;
        case Qt::Key_9:         return bt::KeyCode::NUM9;
        default:                return -1;
    }
}

class BounceTalesWindow : public QOpenGLWindow, protected QOpenGLFunctions {
public:
    BounceTalesWindow(bt::BounceGame &game, const std::string &startScene)
        : m_game(game), m_startScene(startScene) {
        setTitle("Bounce Tales HD — 弹球传说");
        resize(1280, 768);

        m_timer.setTimerType(Qt::PreciseTimer);
        m_timer.setInterval(16);
        connect(&m_timer, &QTimer::timeout, this, [this]() {
            int dt = m_clock.isValid() ? static_cast<int>(m_clock.restart()) : 16;
            m_game.tickFrame(dt);
            if (m_game.reqQuit) {
                QGuiApplication::quit();
                return;
            }
            update();
        });
    }

protected:
    void initializeGL() override {
        initializeOpenGLFunctions();
        if (!m_game.renderer.initGL(this, &m_game.res)) {
            std::fprintf(stderr, "[BT] Failed to initialize GLES 2.0 renderer!\n");
            QGuiApplication::exit(1);
            return;
        }
        if (!m_startScene.empty()) {
            if (m_startScene == "title") {
                m_game.changeScene(bt::GameScene::MENU_TITLE);
            } else if (m_startScene == "chapters") {
                m_game.changeScene(bt::GameScene::MENU_LEVEL_SELECT);
            } else if (m_startScene == "guide") {
                m_game.changeScene(bt::GameScene::MENU_GUIDE);
            } else if (m_startScene == "scores") {
                m_game.changeScene(bt::GameScene::MENU_HIGH_SCORES);
            }
        }
        m_clock.start();
        m_timer.start();
    }

    void paintGL() override {
        qreal dpr = devicePixelRatio();
        int physW = std::max(1, int(std::lround(width() * dpr)));
        int physH = std::max(1, int(std::lround(height() * dpr)));
        // Automatically rotate 90 deg CW on Lumia 1020 portrait panel (768x1280 -> 1280x768 landscape!)
        bool rot90 = (physH > physW);
        m_game.renderFrame(physW, physH, rot90);
    }

    void keyPressEvent(QKeyEvent *e) override {
        if (e->isAutoRepeat()) return;
        if (e->key() == Qt::Key_H) {
            m_game.showTouchOverlay = !m_game.showTouchOverlay;
            return;
        }
        int k = qtKeyToBtKey(e->key());
        if (k >= 0) m_game.onKeyPress(k);
    }

    void keyReleaseEvent(QKeyEvent *e) override {
        if (e->isAutoRepeat()) return;
        int k = qtKeyToBtKey(e->key());
        if (k >= 0) m_game.onKeyRelease(k);
    }

    void mousePressEvent(QMouseEvent *e) override {
        if (e->source() != Qt::MouseEventNotSynthesized) return;
        qreal dpr = devicePixelRatio();
        float lx = 0, ly = 0;
        m_game.renderer.physToLogical(float(e->position().x() * dpr), float(e->position().y() * dpr), lx, ly);
        m_mouseDown = true;
        if (m_game.isInMenu() || m_game.gameMainState() == 2) {
            m_game.onPointerPress(lx, ly);
        } else {
            m_game.onTouchUpdate({{0, lx, ly}});
        }
    }

    void mouseMoveEvent(QMouseEvent *e) override {
        if (!m_mouseDown || e->source() != Qt::MouseEventNotSynthesized) return;
        qreal dpr = devicePixelRatio();
        float lx = 0, ly = 0;
        m_game.renderer.physToLogical(float(e->position().x() * dpr), float(e->position().y() * dpr), lx, ly);
        if (m_game.isInMenu() || m_game.gameMainState() == 2) {
            m_game.onPointerMove(lx, ly);
        } else {
            m_game.onTouchUpdate({{0, lx, ly}});
        }
    }

    void mouseReleaseEvent(QMouseEvent *e) override {
        if (!m_mouseDown || e->source() != Qt::MouseEventNotSynthesized) return;
        m_mouseDown = false;
        qreal dpr = devicePixelRatio();
        float lx = 0, ly = 0;
        m_game.renderer.physToLogical(float(e->position().x() * dpr), float(e->position().y() * dpr), lx, ly);
        if (m_game.isInMenu() || m_game.gameMainState() == 2) {
            m_game.onPointerRelease(lx, ly);
        } else {
            m_game.onTouchUpdate({});
        }
    }

    bool event(QEvent *e) override {
        switch (e->type()) {
            case QEvent::TouchBegin:
            case QEvent::TouchUpdate:
            case QEvent::TouchEnd:
            case QEvent::TouchCancel: {
                auto *te = static_cast<QTouchEvent*>(e);
                qreal dpr = devicePixelRatio();
                std::vector<bt::TouchFinger> active;
                for (const auto &pt : te->points()) {
                    if (pt.state() == QEventPoint::Released) continue;
                    float lx = 0, ly = 0;
                    m_game.renderer.physToLogical(float(pt.position().x() * dpr),
                                                  float(pt.position().y() * dpr), lx, ly);
                    active.push_back({pt.id(), lx, ly});
                }

                if (m_game.isInMenu() || m_game.gameMainState() == 2) {
                    if (e->type() == QEvent::TouchBegin && !te->points().isEmpty()) {
                        const auto &pt = te->points().first();
                        float lx = 0, ly = 0;
                        m_game.renderer.physToLogical(float(pt.position().x() * dpr),
                                                      float(pt.position().y() * dpr), lx, ly);
                        m_primaryTouchId = pt.id();
                        m_game.onPointerPress(lx, ly);
                    } else if (e->type() == QEvent::TouchUpdate) {
                        for (const auto &pt : te->points()) {
                            if (pt.id() == m_primaryTouchId) {
                                float lx = 0, ly = 0;
                                m_game.renderer.physToLogical(float(pt.position().x() * dpr),
                                                              float(pt.position().y() * dpr), lx, ly);
                                m_game.onPointerMove(lx, ly);
                            }
                        }
                    } else {
                        for (const auto &pt : te->points()) {
                            if (pt.id() == m_primaryTouchId) {
                                float lx = 0, ly = 0;
                                m_game.renderer.physToLogical(float(pt.position().x() * dpr),
                                                              float(pt.position().y() * dpr), lx, ly);
                                m_game.onPointerRelease(lx, ly);
                                m_primaryTouchId = -1;
                            }
                        }
                    }
                    m_game.onTouchUpdate({});
                } else {
                    m_primaryTouchId = -1;
                    m_game.onTouchUpdate(active);
                }
                te->accept();
                return true;
            }
            default:
                return QOpenGLWindow::event(e);
        }
    }

private:
    bt::BounceGame &m_game;
    std::string m_startScene;
    QTimer m_timer;
    QElapsedTimer m_clock;
    bool m_mouseDown = false;
    int m_primaryTouchId = -1;
};

} // namespace

int main(int argc, char **argv) {
    std::string packArg;
    std::string startScene;
    bool useChinese = true;
    int startLevel = -1;
    bool unlockAll = false;
    bool smokeTest = false;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--pack") == 0 && i + 1 < argc) {
            packArg = argv[++i];
        } else if (std::strcmp(argv[i], "--level") == 0 && i + 1 < argc) {
            startLevel = std::atoi(argv[++i]);
        } else if (std::strcmp(argv[i], "--scene") == 0 && i + 1 < argc) {
            startScene = argv[++i];
        } else if (std::strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            ++i;
            useChinese = (std::strcmp(argv[i], "en") != 0);
        } else if (std::strcmp(argv[i], "--unlock-all") == 0) {
            unlockAll = true;
        } else if (std::strcmp(argv[i], "--smoke-test") == 0) {
            smokeTest = true;
        }
    }

    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGLES);
    fmt.setVersion(2, 0);
    fmt.setDepthBufferSize(0);
    fmt.setStencilBufferSize(0);
    fmt.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QGuiApplication app(argc, argv);
    app.setApplicationName("lumia-bouncetales");
    app.setDesktopFileName("lumia-bouncetales");

    std::string packDir = findPackDir(packArg);
    bt::BounceGame game;

    if (smokeTest) {
        if (!game.res.init(packDir)) {
            std::fprintf(stderr, "[BT] Smoke test: failed to load pack '%s'\n", packDir.c_str());
            return 1;
        }
        game.res.setUseChinese(useChinese);
        bool ok = game.smokeTestAllLevels();
        std::fprintf(stderr, "[BT] Smoke test %s!\n", ok ? "PASSED (all 15 chapters)" : "FAILED");
        return ok ? 0 : 1;
    }

    if (!game.init(packDir, useChinese, startLevel, unlockAll)) {
        std::fprintf(stderr, "[BT] Failed to initialize Bounce Tales HD from '%s'\n", packDir.c_str());
        return 1;
    }

    BounceTalesWindow win(game, startScene);
    win.showFullScreen();
    return app.exec();
}
