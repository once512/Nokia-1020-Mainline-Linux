// SPDX-License-Identifier: GPL-2.0-only
/*
 * lumia-shell — Pure-Black AMOLED Metro/N9 Qt6 Desktop Shell
 * for Nokia Lumia 1020 (RM-875 / eos) running Mainline Linux 6.12 LTS.
 *
 * Designed for 768x1280 Samsung Tanya AMOLED + Sway (WLR_RENDERER=pixman)
 * using Qt6 Widgets (native Wayland wl_shm 2D rendering, zero 3D GPU overhead,
 * pure #000000 OLED black background to save power & eliminate burn-in).
 */

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventPoint>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QScroller>
#include <QSlider>
#include <QSocketNotifier>
#include <QStackedWidget>
#include <QTextStream>
#include <QTimer>
#include <QTouchEvent>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

#if !defined(__GLIBC__)
/* Alpine v3.24 qt6-qtbase 6.11.1 references renameat2(2), which musl 1.2.6-r3
 * does not export yet; bridge directly to Linux 6.12 native SYS_renameat2. */
extern "C" int renameat2(int olddirfd, const char *oldpath,
                         int newdirfd, const char *newpath, unsigned int flags) {
    return (int)::syscall(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags);
}
#endif

static int g_sig_fd[2] = {-1, -1};

static void posixSignalHandler(int sig) {
    char c = (sig == SIGUSR1) ? 'H' : 'B';
    if (g_sig_fd[0] >= 0) {
        ssize_t unused = ::write(g_sig_fd[0], &c, 1);
        (void)unused;
    }
}

static QString readTrimmed(const QString &path, const QString &fallback = QString()) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return fallback;
    return QString::fromUtf8(f.readAll()).trimmed();
}

static bool writeString(const QString &path, const QString &val) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return false;
    f.write(val.toUtf8());
    return true;
}

static QJsonObject mpvIpcQuery(const QByteArray &jsonCmd, const char *sockPath = "/run/lumia-mpv.sock") {
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return {};
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, sockPath, sizeof(addr.sun_path) - 1);
    if (::connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return {};
    }
    QByteArray line = jsonCmd;
    if (!line.endsWith('\n')) line.append('\n');
    ssize_t wr = ::write(fd, line.constData(), (size_t)line.size());
    if (wr != line.size()) {
        ::close(fd);
        return {};
    }
    QByteArray resp;
    struct pollfd pfd { fd, POLLIN, 0 };
    if (::poll(&pfd, 1, 70) > 0 && (pfd.revents & POLLIN)) {
        char buf[1024];
        ssize_t rd = ::read(fd, buf, sizeof(buf));
        if (rd > 0) resp.append(buf, (int)rd);
    }
    ::close(fd);
    for (const QByteArray &part : resp.split('\n')) {
        if (part.trimmed().isEmpty()) continue;
        QJsonDocument doc = QJsonDocument::fromJson(part);
        if (doc.isObject() && doc.object().contains("error"))
            return doc.object();
    }
    return {};
}

static QString fmtSec(double sec) {
    if (sec < 0) sec = 0;
    int s = (int)sec;
    return QString("%1:%2").arg(s / 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'));
}

static QString findBacklightPath() {
    QDir d("/sys/class/backlight");
    const auto entries = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    if (!entries.isEmpty())
        return "/sys/class/backlight/" + entries.first() + "/brightness";
    return "/sys/class/backlight/4700000.dsi.0/brightness";
}

struct SysSnapshot {
    int batCap = -1;
    int batMv = 0;
    QString batStatus = "Unknown";
    bool usbOnline = false;
    int usbMv = 0;
    int maxSocTempC = 0;
    QVector<QPair<QString, double>> thermals;
    double ramUsedMb = 0;
    double ramTotalMb = 0;
    double xfsUsedGb = 0;
    double xfsTotalGb = 0;
    double xfsFreeGb = 0;
    bool wifiUp = false;
    QString wifiIp;
    bool btReady = false;
    QString usbState;
    QString uptimeStr;
    QString kernelStr;
};

static SysSnapshot sampleSystem() {
    SysSnapshot s;
    s.batCap = readTrimmed("/sys/class/power_supply/pm8921-battery/capacity", "-1").toInt();
    s.batMv = readTrimmed("/sys/class/power_supply/pm8921-battery/voltage_now", "0").toInt() / 1000;
    s.batStatus = readTrimmed("/sys/class/power_supply/pm8921-battery/status", "Unknown");
    s.usbOnline = (readTrimmed("/sys/class/power_supply/pm8921-usb/online", "0") == "1");
    s.usbMv = readTrimmed("/sys/class/power_supply/pm8921-usb/voltage_now", "0").toInt() / 1000;

    QDir td("/sys/class/thermal");
    auto zones = td.entryList({"thermal_zone*"}, QDir::Dirs, QDir::Name);
    int maxT = 0;
    for (const auto &z : zones) {
        QString type = readTrimmed("/sys/class/thermal/" + z + "/type");
        int mc = readTrimmed("/sys/class/thermal/" + z + "/temp", "0").toInt();
        double deg = mc / 1000.0;
        if (!type.isEmpty())
            s.thermals.append({type, deg});
        if (!type.contains("battery") && (int)deg > maxT)
            maxT = (int)deg;
    }
    s.maxSocTempC = maxT;

    // Memory
    QFile mf("/proc/meminfo");
    if (mf.open(QIODevice::ReadOnly | QIODevice::Text)) {
        long totalKb = 0, availKb = 0;
        while (!mf.atEnd()) {
            QString line = QString::fromUtf8(mf.readLine());
            if (line.startsWith("MemTotal:"))
                totalKb = line.simplified().section(' ', 1, 1).toLong();
            else if (line.startsWith("MemAvailable:"))
                availKb = line.simplified().section(' ', 1, 1).toLong();
        }
        s.ramTotalMb = totalKb / 1024.0;
        s.ramUsedMb = (totalKb - availKb) / 1024.0;
    }

    // XFS rootfs
    struct statvfs st {};
    if (::statvfs("/", &st) == 0 && st.f_blocks > 0) {
        double bsz = (double)st.f_frsize;
        s.xfsTotalGb = (st.f_blocks * bsz) / (1024.0 * 1024.0 * 1024.0);
        s.xfsFreeGb = (st.f_bavail * bsz) / (1024.0 * 1024.0 * 1024.0);
        s.xfsUsedGb = s.xfsTotalGb - s.xfsFreeGb;
    }

    s.wifiUp = (readTrimmed("/sys/class/net/wlan0/operstate", "down") == "up");
    s.btReady = QFile::exists("/sys/class/bluetooth/hci0");

    QDir ud("/sys/class/udc");
    auto udcs = ud.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    if (!udcs.isEmpty())
        s.usbState = readTrimmed("/sys/class/udc/" + udcs.first() + "/state", "unknown");

    double upSec = readTrimmed("/proc/uptime", "0").section(' ', 0, 0).toDouble();
    int upMin = (int)(upSec / 60.0);
    int h = upMin / 60, m = upMin % 60;
    s.uptimeStr = (h > 0) ? QString("%1h %2m").arg(h).arg(m) : QString("%1m").arg(m);
    s.kernelStr = readTrimmed("/proc/sys/kernel/osrelease", "6.12");
    return s;
}

/* =========================================================================
 * Custom Top Status Bar (pure #000000 AMOLED, 58px height)
 * ========================================================================= */
class StatusBar : public QWidget {
    Q_OBJECT
public:
    explicit StatusBar(QWidget *parent = nullptr) : QWidget(parent) {
        setFixedHeight(58);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    void updateSnapshot(const SysSnapshot &snap) {
        m_snap = snap;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Qt::black);

        // Subtle hairline at bottom
        p.setPen(QColor("#1A1A22"));
        p.drawLine(0, height() - 1, width(), height() - 1);

        // Left: Time + NOKIA badge
        QFont fTime = font();
        fTime.setPixelSize(26);
        fTime.setBold(true);
        p.setFont(fTime);
        p.setPen(QColor("#F4F6FA"));
        QString timeStr = QDateTime::currentDateTime().toString("HH:mm");
        p.drawText(QRect(20, 0, 110, height()), Qt::AlignVCenter | Qt::AlignLeft, timeStr);

        QFont fBrand = font();
        fBrand.setPixelSize(16);
        fBrand.setBold(true);
        fBrand.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
        p.setFont(fBrand);
        p.setPen(QColor("#00AEEF"));
        p.drawText(QRect(112, 2, 130, height()), Qt::AlignVCenter | Qt::AlignLeft, "NOKIA");

        // Right indicators: Battery icon + %, USB, Wi-Fi, SoC temp
        int rx = width() - 20;

        // Battery icon (34x18)
        int bw = 36, bh = 18;
        int bx = rx - bw - 4;
        int by = (height() - bh) / 2;
        p.setPen(QPen(QColor("#9BA3B0"), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(bx, by, bw, bh, 3, 3);
        p.fillRect(bx + bw, by + 5, 4, bh - 10, QColor("#9BA3B0"));

        int cap = qBound(0, m_snap.batCap < 0 ? 50 : m_snap.batCap, 100);
        QColor bCol = (cap <= 20) ? QColor("#FF3B30")
                    : (m_snap.usbOnline ? QColor("#30D158") : QColor("#00AEEF"));
        int fillW = (bw - 6) * cap / 100;
        if (fillW > 0)
            p.fillRect(bx + 3, by + 3, fillW, bh - 6, bCol);

        rx = bx - 10;

        QFont fStat = font();
        fStat.setPixelSize(19);
        fStat.setBold(true);
        p.setFont(fStat);

        QString capStr = (m_snap.batCap >= 0) ? QString("%1%").arg(m_snap.batCap) : "--%";
        if (m_snap.usbOnline) capStr = "⚡" + capStr;
        QFontMetrics fm(fStat);
        int tw = fm.horizontalAdvance(capStr);
        p.setPen(bCol);
        p.drawText(QRect(rx - tw, 0, tw, height()), Qt::AlignVCenter | Qt::AlignRight, capStr);
        rx -= (tw + 18);

        // Temp pill
        if (m_snap.maxSocTempC > 0) {
            QString tStr = QString("%1°C").arg(m_snap.maxSocTempC);
            QColor tCol = (m_snap.maxSocTempC >= 70) ? QColor("#FF453A")
                        : (m_snap.maxSocTempC >= 58) ? QColor("#F0A30A")
                                                     : QColor("#8E96A4");
            int ttw = fm.horizontalAdvance(tStr);
            p.setPen(tCol);
            p.drawText(QRect(rx - ttw, 0, ttw, height()), Qt::AlignVCenter | Qt::AlignRight, tStr);
            rx -= (ttw + 18);
        }

        // Wi-Fi / BT / USB tags
        QStringList tags;
        if (m_snap.wifiUp) tags << "WiFi";
        if (m_snap.btReady) tags << "BT";
        if (m_snap.usbOnline) tags << "USB";
        if (!tags.isEmpty()) {
            QString tagStr = tags.join(" · ");
            QFont fTag = font();
            fTag.setPixelSize(16);
            p.setFont(fTag);
            QFontMetrics fm2(fTag);
            int w2 = fm2.horizontalAdvance(tagStr);
            p.setPen(QColor("#8FA0B8"));
            p.drawText(QRect(rx - w2, 0, w2, height()), Qt::AlignVCenter | Qt::AlignRight, tagStr);
        }
    }

private:
    SysSnapshot m_snap;
};

/* =========================================================================
 * Custom Lumia Pure-Black Metro Live Tile with Crisp Vector Icon
 * ========================================================================= */
class MetroTile : public QWidget {
    Q_OBJECT
public:
    enum IconKind { Camera, Usb, Music, Video, Games, Terminal, Settings, Hardware };

    MetroTile(const QString &title, const QString &subtitle,
              const QColor &accent, IconKind icon, bool hero = false, QWidget *parent = nullptr)
        : QWidget(parent), m_title(title), m_subtitle(subtitle),
          m_accent(accent), m_icon(icon), m_hero(hero) {
        setMinimumHeight(hero ? 156 : 168);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
    }

    void setSubtitle(const QString &sub) {
        if (m_subtitle != sub) {
            m_subtitle = sub;
            update();
        }
    }

signals:
    void clicked();

protected:
    void mousePressEvent(QMouseEvent *e) override {
        m_pressed = true;
        m_pressPos = e->pos();
        update();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (m_pressed && (e->pos() - m_pressPos).manhattanLength() > 24) {
            m_pressed = false;
            update();
        }
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        bool fire = m_pressed && rect().contains(e->pos());
        m_pressed = false;
        update();
        if (fire) emit clicked();
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        QRectF r = rect().adjusted(2, 2, -2, -2);
        if (m_pressed) r.adjust(4, 4, -4, -4);

        // OLED-friendly dark rich Metro tile with bold accent fill or dark tinted Metro surface
        QColor bg = m_pressed ? m_accent.lighter(115) : m_accent;
        // Keep dark AMOLED aesthetic while preserving vibrant iconic Lumia tile identity
        if (!m_pressed) {
            bg = QColor::fromRgb(
                (int)(m_accent.red() * 0.24 + 12),
                (int)(m_accent.green() * 0.24 + 12),
                (int)(m_accent.blue() * 0.24 + 16));
        }

        QPainterPath path;
        path.addRoundedRect(r, 8, 8);
        p.fillPath(path, bg);

        // Signature crisp Metro left accent bar
        p.save();
        p.setClipPath(path);
        p.fillRect(QRectF(r.left(), r.top(), 8, r.height()), m_accent);
        p.restore();

        // Subtle crisp border
        p.setPen(QPen(m_pressed ? m_accent.lighter(140) : QColor(m_accent.red(), m_accent.green(), m_accent.blue(), 110), 1.5));
        p.drawPath(path);

        // Vector Icon
        QRectF iconBox = m_hero
            ? QRectF(r.right() - 102, r.center().y() - 36, 72, 72)
            : QRectF(r.left() + 26, r.top() + 22, 54, 54);
        drawIcon(p, iconBox, m_pressed ? Qt::white : m_accent.lighter(135));

        // Title & Subtitle
        QFont fTitle = font();
        fTitle.setPixelSize(m_hero ? 30 : 25);
        fTitle.setBold(true);
        p.setFont(fTitle);
        p.setPen(Qt::white);

        QRectF titleRect = m_hero
            ? QRectF(r.left() + 28, r.top() + 28, r.width() - 140, 44)
            : QRectF(r.left() + 24, r.bottom() - 78, r.width() - 36, 36);
        p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, m_title);

        QFont fSub = font();
        fSub.setPixelSize(m_hero ? 20 : 17);
        p.setFont(fSub);
        p.setPen(m_pressed ? QColor("#F0F0F0") : QColor("#B4BCC8"));

        QRectF subRect = m_hero
            ? QRectF(r.left() + 28, r.top() + 78, r.width() - 140, 56)
            : QRectF(r.left() + 24, r.bottom() - 40, r.width() - 36, 28);
        p.drawText(subRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, m_subtitle);
    }

private:
    void drawIcon(QPainter &p, const QRectF &b, const QColor &col) {
        p.save();
        p.setPen(QPen(col, 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        qreal cx = b.center().x(), cy = b.center().y(), s = qMin(b.width(), b.height());
        switch (m_icon) {
        case Camera:
            // PureView iconic camera ring!
            p.drawEllipse(QPointF(cx, cy), s * 0.44, s * 0.44);
            p.drawEllipse(QPointF(cx, cy), s * 0.24, s * 0.24);
            p.setBrush(col);
            p.drawEllipse(QPointF(cx + s * 0.22, cy - s * 0.22), s * 0.06, s * 0.06);
            break;
        case Usb:
            p.drawLine(QPointF(cx, b.bottom() - 6), QPointF(cx, b.top() + 8));
            p.drawLine(QPointF(cx, cy + 8), QPointF(cx - s * 0.26, cy - 8));
            p.drawLine(QPointF(cx, cy + 2), QPointF(cx + s * 0.26, cy - 14));
            p.setBrush(col);
            p.drawEllipse(QPointF(cx, b.bottom() - 6), 5, 5);
            p.drawEllipse(QPointF(cx - s * 0.26, cy - 8), 4, 4);
            p.drawRect(QRectF(cx + s * 0.26 - 4, cy - 18, 8, 8));
            break;
        case Music:
            p.drawLine(QPointF(cx - 8, cy + 12), QPointF(cx - 8, cy - 16));
            p.drawLine(QPointF(cx + 14, cy + 8), QPointF(cx + 14, cy - 20));
            p.drawLine(QPointF(cx - 8, cy - 16), QPointF(cx + 14, cy - 20));
            p.setBrush(col);
            p.drawEllipse(QPointF(cx - 13, cy + 13), 6, 5);
            p.drawEllipse(QPointF(cx + 9, cy + 9), 6, 5);
            break;
        case Video: {
            p.drawRoundedRect(b.adjusted(4, 8, -4, -8), 6, 6);
            QPainterPath tri;
            tri.moveTo(cx - 6, cy - 10);
            tri.lineTo(cx + 12, cy);
            tri.lineTo(cx - 6, cy + 10);
            tri.closeSubpath();
            p.fillPath(tri, col);
            break;
        }
        case Games:
            p.drawRoundedRect(b.adjusted(2, 12, -2, -10), 12, 12);
            p.drawLine(QPointF(cx - 14, cy + 1), QPointF(cx - 4, cy + 1));
            p.drawLine(QPointF(cx - 9, cy - 4), QPointF(cx - 9, cy + 6));
            p.setBrush(col);
            p.drawEllipse(QPointF(cx + 9, cy - 2), 3, 3);
            p.drawEllipse(QPointF(cx + 15, cy + 4), 3, 3);
            break;
        case Terminal:
            p.drawRoundedRect(b.adjusted(3, 6, -3, -6), 6, 6);
            p.drawLine(QPointF(cx - 12, cy - 7), QPointF(cx - 3, cy));
            p.drawLine(QPointF(cx - 3, cy), QPointF(cx - 12, cy + 7));
            p.drawLine(QPointF(cx + 2, cy + 7), QPointF(cx + 13, cy + 7));
            break;
        case Settings:
            p.drawLine(QPointF(b.left() + 6, cy - 12), QPointF(b.right() - 6, cy - 12));
            p.drawLine(QPointF(b.left() + 6, cy),      QPointF(b.right() - 6, cy));
            p.drawLine(QPointF(b.left() + 6, cy + 12), QPointF(b.right() - 6, cy + 12));
            p.setBrush(col);
            p.drawEllipse(QPointF(cx - 8, cy - 12), 5, 5);
            p.drawEllipse(QPointF(cx + 10, cy), 5, 5);
            p.drawEllipse(QPointF(cx - 2, cy + 12), 5, 5);
            break;
        case Hardware:
            p.drawRoundedRect(b.adjusted(10, 10, -10, -10), 4, 4);
            p.drawRect(b.adjusted(19, 19, -19, -19));
            for (int k = -1; k <= 1; k++) {
                qreal d = k * 10;
                p.drawLine(QPointF(cx + d, b.top() + 3), QPointF(cx + d, b.top() + 9));
                p.drawLine(QPointF(cx + d, b.bottom() - 9), QPointF(cx + d, b.bottom() - 3));
                p.drawLine(QPointF(b.left() + 3, cy + d), QPointF(b.left() + 9, cy + d));
                p.drawLine(QPointF(b.right() - 9, cy + d), QPointF(b.right() - 3, cy + d));
            }
            break;
        }
        p.restore();
    }

    QString m_title, m_subtitle;
    QColor m_accent;
    IconKind m_icon;
    bool m_hero = false;
    bool m_pressed = false;
    QPoint m_pressPos;
};

/* =========================================================================
 * Custom Pure-Black AMOLED Multi-Touch USB HID Trackpad
 * Native Synaptics F12 10-point Qt6 QTouchEvent -> 5-byte USB HID Mouse
 * (/dev/hidg1: 5 Buttons + Rel X/Y + V-Wheel + H-Pan) + Keyboard (/dev/hidg0).
 *
 * Gestures:
 *   1-Finger: Cursor move (speed curve), Tap=Left Click, Double-Tap & Hold=Drag
 *   2-Finger: Tap=Right Click, Swipe=Smooth V/H Scroll, Pinch=Ctrl+Scroll Zoom
 *   3-Finger: Tap=Middle Click, Up=Win Overview, Down=Win+D Desktop,
 *             Left/Right=Back/Forward (or Alt+Tab switchable)
 *   4-Finger: Tap=Toggle Fullscreen Glass Trackpad Mode
 *
 * Device FDs are opened only during active touch gestures so ConfigFS mode
 * switches never encounter EBUSY on hid.mouse / hid.kbd teardown.
 * ========================================================================= */
class HidTouchpad : public QWidget {
    Q_OBJECT
public:
    explicit HidTouchpad(QWidget *parent = nullptr) : QWidget(parent) {
        setMinimumHeight(280);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_AcceptTouchEvents, true);
    }

    ~HidTouchpad() override {
        releaseCtrl();
        closeHid();
    }

    void setHidReady(bool ready) {
        if (m_hidReady != ready) {
            m_hidReady = ready;
            update();
        }
    }

    void setNaturalScroll(bool nat) { m_naturalScroll = nat; update(); }
    void setSensitivity(double mult) { m_sensMult = mult; update(); }
    void setThreeFingerAltTab(bool altTab) { m_threeAltTab = altTab; update(); }

    void setDragLocked(bool locked) {
        if (m_dragLocked == locked) return;
        m_dragLocked = locked;
        if (QFile::exists("/dev/hidg1")) {
            int fd = ::open("/dev/hidg1", O_WRONLY | O_NONBLOCK);
            if (fd >= 0) {
                writeReportNb(fd, (const uint8_t *)(locked ? "\x01\x00\x00\x00\x00" : "\x00\x00\x00\x00\x00"), 5);
                ::close(fd);
            }
        }
        emit statusHint(locked ? "左键拖拽已锁定：滑动拖曳，再点“拖拽锁”释放" : "左键拖拽锁已释放");
        update();
    }

signals:
    void statusHint(const QString &msg);
    void toggleFullscreenRequested();
    void dragLockChanged(bool locked);

protected:
    bool event(QEvent *ev) override {
        switch (ev->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
            handleTouchEvent(static_cast<QTouchEvent *>(ev));
            ev->accept();
            return true;
        default:
            return QWidget::event(ev);
        }
    }

    // Fallback for real physical mouse pointer input (ignores touch-synthesized mouse events)
    void mousePressEvent(QMouseEvent *e) override {
        if (m_inTouchSeq || e->source() != Qt::MouseEventNotSynthesized) return;
        m_mouseFallback = true;
        m_fbPressPos = e->position();
        m_fbLastPos = e->position();
        m_fbMoved = false;
        m_accumX = m_accumY = 0.0;
        m_fbTimer.start();
        openMouseFd();
        m_fingers = {{0, e->position()}};
        m_mode = ModeSingleMove;
        update();
    }

    void mouseMoveEvent(QMouseEvent *e) override {
        if (!m_mouseFallback || e->source() != Qt::MouseEventNotSynthesized) return;
        QPointF d = e->position() - m_fbLastPos;
        m_fbLastPos = e->position();
        if (std::hypot(e->position().x() - m_fbPressPos.x(), e->position().y() - m_fbPressPos.y()) > 12.0)
            m_fbMoved = true;
        emitPointerMove(d, m_dragLocked ? 0x01 : 0x00);
        m_fingers = {{0, e->position()}};
        update();
    }

    void mouseReleaseEvent(QMouseEvent *e) override {
        if (!m_mouseFallback || e->source() != Qt::MouseEventNotSynthesized) return;
        bool wasTap = !m_fbMoved && m_fbTimer.elapsed() < 260;
        m_mouseFallback = false;
        m_mode = ModeIdle;
        m_fingers.clear();
        closeHid();
        if (wasTap && m_hidReady) {
            QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"click", "left"});
            emit statusHint("轻点 -> 鼠标左键单击");
        }
        update();
    }

    void leaveEvent(QEvent *) override {
        if (m_mouseFallback) {
            m_mouseFallback = false;
            m_mode = ModeIdle;
            m_fingers.clear();
            closeHid();
            update();
        }
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), Qt::black);

        QRectF r = rect().adjusted(2, 2, -2, -2);
        QPainterPath path;
        path.addRoundedRect(r, 12, 12);
        p.fillPath(path, QColor("#070A10"));

        // Subtle AMOLED precision dot grid
        p.save();
        p.setClipPath(path);
        p.setPen(QColor("#151F2E"));
        for (int x = 34; x < width() - 18; x += 44) {
            for (int y = 44; y < height() - 18; y += 44) {
                p.drawPoint(x, y);
                p.drawPoint(x + 1, y);
            }
        }
        p.restore();

        bool touching = !m_fingers.isEmpty();
        QColor modeCol = activeAccentColor();
        QColor borderCol = touching ? modeCol
                         : (m_dragLocked ? QColor("#30D158")
                         : (m_hidReady ? QColor("#243652") : QColor("#5A3A10")));
        p.setPen(QPen(borderCol, (touching || m_dragLocked) ? 2.5 : 1.5));
        p.drawPath(path);

        // Top-left live channel dot & text
        QColor dotCol = m_hidReady ? QColor("#30D158") : QColor("#F0A30A");
        p.setBrush(dotCol);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(20, 22), 5.5, 5.5);

        QFont fTop = font();
        fTop.setPixelSize(15);
        fTop.setBold(true);
        p.setFont(fTop);
        p.setPen(m_hidReady ? QColor("#8EE6A8") : QColor("#F5C26B"));
        p.drawText(QRectF(33, 9, r.width() - 210, 26), Qt::AlignVCenter | Qt::AlignLeft,
                   m_hidReady ? "10点触控 · 5键双向滚轮 HID 就绪"
                              : "HID 未启用 · 请切至“调试+键鼠”或“纯键鼠”");

        // Top-right gesture badge pill
        QString pill = activeBadgeText();
        QFontMetrics fmTop(fTop);
        int pw = fmTop.horizontalAdvance(pill) + 22;
        QRectF pillRect(r.right() - pw - 10, 8, pw, 26);
        p.setBrush(touching || m_dragLocked ? QColor(modeCol.red(), modeCol.green(), modeCol.blue(), 42) : QColor("#111722"));
        p.setPen(QPen(touching || m_dragLocked ? modeCol : QColor("#263449"), 1.2));
        p.drawRoundedRect(pillRect, 13, 13);
        p.setPen(touching || m_dragLocked ? modeCol.lighter(135) : QColor("#8FA0B8"));
        p.drawText(pillRect, Qt::AlignCenter, pill);

        // Center watermark & quick gesture guide (dims gracefully when touching)
        qreal cy = r.center().y();
        QFont fMid = font();
        fMid.setPixelSize(26);
        fMid.setBold(true);
        p.setFont(fMid);
        p.setPen(touching ? QColor("#1D293A") : QColor("#3D4E68"));
        p.drawText(QRectF(r.left() + 14, cy - 68, r.width() - 28, 36), Qt::AlignCenter, "AMOLED 多点触控板");

        QFont fGuide = font();
        fGuide.setPixelSize(15);
        p.setFont(fGuide);
        p.setPen(touching ? QColor("#182230") : QColor("#566782"));
        QStringList guides = {
            "单指：滑动移光标 · 轻点左键 · 双击按住拖拽",
            "双指：轻点右键 · 上下左右滚动 · 捏合缩放",
            "三指：轻点中键 · 上滑总览 · 下滑桌面 · 左右后退前进",
            "四指轻点：一键切换全屏巨幕触控板"
        };
        for (int i = 0; i < guides.size(); ++i) {
            p.drawText(QRectF(r.left() + 14, cy - 22 + i * 24, r.width() - 28, 22),
                       Qt::AlignCenter, guides[i]);
        }

        // Real-time multi-finger visual rings + vector bridges!
        if (touching) {
            p.save();
            p.setClipPath(path);

            // Connect multi-finger bridges (line for 2 fingers, polygon for 3+ fingers)
            if (m_fingers.size() == 2) {
                QPen bridgePen(modeCol, 2.0, (m_mode == ModeTwoPinch) ? Qt::DashLine : Qt::SolidLine);
                p.setPen(bridgePen);
                p.drawLine(m_fingers[0].pos, m_fingers[1].pos);
            } else if (m_fingers.size() >= 3) {
                QPen polyPen(QColor(modeCol.red(), modeCol.green(), modeCol.blue(), 170), 2.0);
                p.setPen(polyPen);
                p.setBrush(QColor(modeCol.red(), modeCol.green(), modeCol.blue(), 22));
                QPolygonF poly;
                for (const auto &fg : m_fingers) poly << fg.pos;
                p.drawPolygon(poly);
            }

            // Draw individual glowing finger rings with index labels
            QFont fIdx = font();
            fIdx.setPixelSize(15);
            fIdx.setBold(true);
            p.setFont(fIdx);
            for (int i = 0; i < m_fingers.size(); ++i) {
                QPointF pt = m_fingers[i].pos;
                p.setBrush(QColor(modeCol.red(), modeCol.green(), modeCol.blue(), 34));
                p.setPen(QPen(modeCol, 2.2));
                p.drawEllipse(pt, 34, 34);
                p.setBrush(modeCol);
                p.setPen(Qt::NoPen);
                p.drawEllipse(pt, 10, 10);
                p.setPen(Qt::black);
                p.drawText(QRectF(pt.x() - 10, pt.y() - 10, 20, 20), Qt::AlignCenter, QString::number(i + 1));
            }

            // Bottom-right live telemetry readout
            if (!m_liveTelemetry.isEmpty()) {
                QFont fTel = font();
                fTel.setPixelSize(15);
                fTel.setBold(true);
                p.setFont(fTel);
                p.setPen(modeCol.lighter(130));
                p.drawText(r.adjusted(14, 0, -14, -8), Qt::AlignBottom | Qt::AlignRight, m_liveTelemetry);
            }
            p.restore();
        }
    }

private:
    enum GestureMode {
        ModeIdle = 0,
        ModeSinglePending,
        ModeSingleMove,
        ModeSingleDrag,
        ModeTwoPending,
        ModeTwoScroll,
        ModeTwoPinch,
        ModeThreePending,
        ModeThreeDone,
        ModeFourPending,
        ModeFourDone
    };

    struct FingerVis {
        int id;
        QPointF pos;
    };

    QColor activeAccentColor() const {
        if (m_dragLocked || m_mode == ModeSingleDrag) return QColor("#30D158");
        switch (m_mode) {
        case ModeTwoPending:
        case ModeTwoScroll:    return QColor("#38BDF8");
        case ModeTwoPinch:     return QColor("#F0A30A");
        case ModeThreePending:
        case ModeThreeDone:    return QColor("#A855F7");
        case ModeFourPending:
        case ModeFourDone:     return QColor("#EC4899");
        default:               return QColor("#00AEEF");
        }
    }

    QString activeBadgeText() const {
        if (m_dragLocked) return "拖拽锁 ON";
        switch (m_mode) {
        case ModeSingleDrag:   return "左键拖拽中";
        case ModeSingleMove:   return "单指光标";
        case ModeTwoScroll:    return "双指滚动";
        case ModeTwoPinch:     return "双指缩放 (Ctrl)";
        case ModeTwoPending:   return "2 指";
        case ModeThreePending:
        case ModeThreeDone:    return "三指手势";
        case ModeFourPending:
        case ModeFourDone:     return "四指手势";
        default:               return QString("%1点多控").arg(m_fingers.isEmpty() ? 10 : m_fingers.size());
        }
    }

    static bool writeReportNb(int fd, const uint8_t *buf, size_t len) {
        if (fd < 0) return false;
        struct pollfd pfd { fd, POLLOUT, 0 };
        if (::poll(&pfd, 1, 14) > 0 && (pfd.revents & POLLOUT)) {
            return ::write(fd, buf, len) == (ssize_t)len;
        }
        return false;
    }

    void openMouseFd() {
        if (m_mouseFd >= 0) return;
        if (QFile::exists("/dev/hidg1")) {
            m_mouseFd = ::open("/dev/hidg1", O_WRONLY | O_NONBLOCK);
            m_hidReady = (m_mouseFd >= 0);
        } else {
            m_hidReady = false;
        }
    }

    void closeHid() {
        if (m_mouseFd >= 0) {
            ::close(m_mouseFd);
            m_mouseFd = -1;
        }
        releaseCtrl();
    }

    void sendMouseRaw(uint8_t btn, int dx, int dy, int vw, int hw) {
        if (m_mouseFd < 0) return;
        uint8_t rep[5] = {
            (uint8_t)(btn & 0x1f),
            (uint8_t)(int8_t)qBound(-127, dx, 127),
            (uint8_t)(int8_t)qBound(-127, dy, 127),
            (uint8_t)(int8_t)qBound(-127, vw, 127),
            (uint8_t)(int8_t)qBound(-127, hw, 127)
        };
        writeReportNb(m_mouseFd, rep, 5);
    }

    void holdCtrl() {
        if (m_ctrlHeld) return;
        if (!QFile::exists("/dev/hidg0")) return;
        m_kbdFd = ::open("/dev/hidg0", O_WRONLY | O_NONBLOCK);
        if (m_kbdFd >= 0) {
            const uint8_t rep[8] = { 0x01, 0, 0, 0, 0, 0, 0, 0 }; // Left Ctrl down
            if (writeReportNb(m_kbdFd, rep, 8))
                m_ctrlHeld = true;
            else {
                ::close(m_kbdFd);
                m_kbdFd = -1;
            }
        }
    }

    void releaseCtrl() {
        if (m_kbdFd >= 0) {
            if (m_ctrlHeld) {
                const uint8_t rel[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
                writeReportNb(m_kbdFd, rel, 8);
            }
            ::close(m_kbdFd);
            m_kbdFd = -1;
        }
        m_ctrlHeld = false;
    }

    void emitPointerMove(const QPointF &d, uint8_t btnMask) {
        double spd = std::hypot(d.x(), d.y());
        double curve = (spd > 22.0) ? 2.25 : ((spd > 10.0) ? 1.75 : ((spd > 3.0) ? 1.35 : 0.95));
        double gain = curve * m_sensMult;
        m_accumX += d.x() * gain;
        m_accumY += d.y() * gain;
        int ix = qBound(-127, (int)m_accumX, 127);
        int iy = qBound(-127, (int)m_accumY, 127);
        if (ix != 0 || iy != 0) {
            m_accumX -= ix;
            m_accumY -= iy;
            sendMouseRaw(btnMask, ix, iy, 0, 0);
            m_liveTelemetry = QString("dx:%1  dy:%2").arg(ix).arg(iy);
        }
    }

    static QPointF computeCentroid(const QVector<FingerVis> &pts) {
        if (pts.isEmpty()) return {};
        double sx = 0, sy = 0;
        for (const auto &p : pts) { sx += p.pos.x(); sy += p.pos.y(); }
        return QPointF(sx / pts.size(), sy / pts.size());
    }

    static double computePairDist(const QVector<FingerVis> &pts) {
        if (pts.size() < 2) return 0.0;
        return std::hypot(pts[1].pos.x() - pts[0].pos.x(), pts[1].pos.y() - pts[0].pos.y());
    }

    void handleTouchEvent(QTouchEvent *te) {
        QVector<FingerVis> active;
        for (const QEventPoint &pt : te->points()) {
            if (pt.state() != QEventPoint::Released) {
                active.append({pt.id(), pt.position()});
            }
        }
        int n = active.size();
        m_fingers = active;

        if (te->type() == QEvent::TouchBegin) {
            m_inTouchSeq = true;
            m_mouseFallback = false;
            m_maxFingers = n;
            m_prevCount = n;
            m_totalTravel = 0.0;
            m_accumX = m_accumY = m_scrollVAcc = m_scrollHAcc = m_pinchAcc = 0.0;
            m_multiLiftLock = false;
            m_liveTelemetry.clear();
            m_seqTimer.start();
            openMouseFd();

            m_startCentroid = computeCentroid(active);
            m_lastCentroid = m_startCentroid;
            m_startPinchDist = computePairDist(active);
            m_lastPinchDist = m_startPinchDist;

            // Apple-style Double-Tap-and-Hold Drag (also doubles as instant zero-lag Double-Click!)
            if (n == 1 && !m_dragLocked && m_lastTapTimer.isValid() && m_lastTapTimer.elapsed() < 280) {
                double tapDist = std::hypot(m_startCentroid.x() - m_lastTapPos.x(),
                                            m_startCentroid.y() - m_lastTapPos.y());
                if (tapDist < 75.0) {
                    m_mode = ModeSingleDrag;
                    sendMouseRaw(0x01, 0, 0, 0, 0);
                    m_lastTapTimer.invalidate();
                    emit statusHint("左键按住拖拽中（松手释放 · 快速抬起即双击）");
                    update();
                    return;
                }
            }

            if (n == 1)      m_mode = ModeSinglePending;
            else if (n == 2) m_mode = ModeTwoPending;
            else if (n == 3) m_mode = ModeThreePending;
            else if (n >= 4) m_mode = ModeFourPending;
            update();
            return;
        }

        if (te->type() == QEvent::TouchEnd || te->type() == QEvent::TouchCancel || n == 0) {
            bool cleanEnd = (te->type() == QEvent::TouchEnd);
            qint64 elapsed = m_seqTimer.elapsed();
            GestureMode endMode = m_mode;
            int maxF = m_maxFingers;

            // Always safely release any held modifiers or drag button first!
            if (m_ctrlHeld) releaseCtrl();
            if (endMode == ModeSingleDrag) {
                sendMouseRaw(0x00, 0, 0, 0, 0);
            }
            closeHid();

            // Trigger clean multi-finger taps
            if (cleanEnd && elapsed < 290) {
                if (maxF == 1 && endMode == ModeSinglePending) {
                    if (m_dragLocked) {
                        setDragLocked(false);
                        emit dragLockChanged(false);
                    } else if (m_hidReady) {
                        QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"click", "left"});
                        m_lastTapTimer.start();
                        m_lastTapPos = m_startCentroid;
                        emit statusHint("单指轻点 -> 左键单击（紧接着再按住滑动可拖拽）");
                    } else {
                        emit statusHint("当前 USB 模式未开启 HID 键鼠");
                    }
                } else if (maxF == 2 && endMode == ModeTwoPending) {
                    if (m_hidReady) {
                        QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"click", "right"});
                        emit statusHint("双指轻点 -> 鼠标右键");
                    }
                } else if (maxF == 3 && endMode == ModeThreePending) {
                    if (m_hidReady) {
                        QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"click", "middle"});
                        emit statusHint("三指轻点 -> 鼠标中键");
                    }
                } else if (maxF >= 4 && endMode == ModeFourPending) {
                    emit statusHint("四指轻点 -> 切换全屏巨幕触控板");
                    emit toggleFullscreenRequested();
                }
            }

            m_inTouchSeq = false;
            m_mode = ModeIdle;
            m_fingers.clear();
            m_liveTelemetry.clear();
            update();
            return;
        }

        // TouchUpdate with n >= 1 active fingers
        if (n > m_maxFingers) m_maxFingers = n;

        // Finger count changed mid-gesture: smoothly promote or lock lift jitter
        if (n != m_prevCount) {
            if (n > m_prevCount) {
                // Promote early single touch to 2/3/4 fingers seamlessly
                if (m_mode == ModeSingleDrag) sendMouseRaw(0x00, 0, 0, 0, 0);
                if (m_ctrlHeld) releaseCtrl();

                if (n == 2 && (m_mode == ModeSinglePending || (m_mode == ModeSingleMove && m_seqTimer.elapsed() < 110 && m_totalTravel < 32.0))) {
                    m_mode = ModeTwoPending;
                } else if (n == 3 && (m_mode == ModeSinglePending || m_mode == ModeTwoPending || (m_mode == ModeTwoScroll && m_seqTimer.elapsed() < 130))) {
                    m_mode = ModeThreePending;
                } else if (n >= 4 && m_mode != ModeFourDone) {
                    m_mode = ModeFourPending;
                }
                m_startCentroid = computeCentroid(active);
                m_lastCentroid = m_startCentroid;
                m_startPinchDist = computePairDist(active);
                m_lastPinchDist = m_startPinchDist;
                m_scrollVAcc = m_scrollHAcc = m_pinchAcc = 0.0;
            } else {
                // Finger(s) lifted while others remain: lock pointer to eliminate lift jitter!
                if (m_ctrlHeld) releaseCtrl();
                if (m_maxFingers >= 2) m_multiLiftLock = true;
                m_lastCentroid = computeCentroid(active);
                m_lastPinchDist = computePairDist(active);
            }
            m_prevCount = n;
            update();
            return;
        }

        // 1-Finger Move / Drag
        if (n == 1 && !m_multiLiftLock) {
            QPointF c = active[0].pos;
            QPointF d = c - m_lastCentroid;
            m_lastCentroid = c;
            m_totalTravel += std::hypot(d.x(), d.y());
            if (m_mode == ModeSinglePending && m_totalTravel > 12.0) {
                m_mode = ModeSingleMove;
            }
            if (m_mode == ModeSingleMove || m_mode == ModeSingleDrag) {
                uint8_t btn = (m_mode == ModeSingleDrag || m_dragLocked) ? 0x01 : 0x00;
                emitPointerMove(d, btn);
            }
        }
        // 2-Finger Smooth Scroll (Vertical + Horizontal AC Pan) & Pinch-to-Zoom (Ctrl + Scroll)
        else if (n == 2 && m_maxFingers == 2) {
            QPointF c = computeCentroid(active);
            double dist = computePairDist(active);
            QPointF dc = c - m_lastCentroid;
            double dd = dist - m_lastPinchDist;
            m_lastCentroid = c;
            m_lastPinchDist = dist;

            double centTravel = std::hypot(c.x() - m_startCentroid.x(), c.y() - m_startCentroid.y());
            double distChange = qAbs(dist - m_startPinchDist);

            if (m_mode == ModeTwoPending) {
                if (distChange > 36.0 && distChange > centTravel * 1.15) {
                    m_mode = ModeTwoPinch;
                    holdCtrl();
                    emit statusHint("双指捏合缩放模式 (按住 Ctrl + 滚轮)");
                } else if (centTravel > 15.0) {
                    m_mode = ModeTwoScroll;
                    emit statusHint(m_naturalScroll ? "双指自然滚动（支持上下 + 左右横滚）" : "双指传统滚动（支持上下 + 左右横滚）");
                }
            }

            if (m_mode == ModeTwoScroll) {
                // Soft axis damping to avoid accidental diagonal wobble
                double dx = dc.x(), dy = dc.y();
                if (qAbs(dy) > qAbs(dx) * 1.7) dx *= 0.2;
                else if (qAbs(dx) > qAbs(dy) * 1.7) dy *= 0.2;

                double vDir = m_naturalScroll ? 1.0 : -1.0;
                double hDir = m_naturalScroll ? -1.0 : 1.0;
                m_scrollVAcc += (dy * vDir) / 24.0;
                m_scrollHAcc += (dx * hDir) / 32.0;

                int vw = qBound(-12, (int)m_scrollVAcc, 12);
                int hw = qBound(-12, (int)m_scrollHAcc, 12);
                if (vw != 0 || hw != 0) {
                    m_scrollVAcc -= vw;
                    m_scrollHAcc -= hw;
                    sendMouseRaw(0x00, 0, 0, vw, hw);
                    m_liveTelemetry = QString("滚轮 V:%1  H:%2").arg(vw).arg(hw);
                }
            } else if (m_mode == ModeTwoPinch) {
                m_pinchAcc += dd / 30.0;
                int zw = qBound(-6, (int)m_pinchAcc, 6);
                if (zw != 0) {
                    m_pinchAcc -= zw;
                    sendMouseRaw(0x00, 0, 0, zw, 0);
                    m_liveTelemetry = (zw > 0) ? "⊕ 放大 (Ctrl+↑)" : "⊖ 缩小 (Ctrl+↓)";
                }
            }
        }
        // 3-Finger Directional System Gestures
        else if (n == 3 && m_maxFingers == 3 && m_mode == ModeThreePending) {
            QPointF c = computeCentroid(active);
            QPointF off = c - m_startCentroid;
            if (std::hypot(off.x(), off.y()) > 76.0) {
                m_mode = ModeThreeDone;
                if (qAbs(off.y()) >= qAbs(off.x())) {
                    if (off.y() < 0) {
                        QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"key", "08", "00"});
                        m_liveTelemetry = "↑ 总览 (Win)";
                        emit statusHint("三指上滑 -> Win 窗口总览 / 开始菜单");
                    } else {
                        QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"key", "08", "07"});
                        m_liveTelemetry = "↓ 显示桌面 (Win+D)";
                        emit statusHint("三指下滑 -> Win+D 显示桌面");
                    }
                } else {
                    if (off.x() < 0) {
                        if (m_threeAltTab) {
                            QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"key", "06", "2b"});
                            m_liveTelemetry = "← 上一窗口";
                            emit statusHint("三指左滑 -> Alt+Shift+Tab 切换上一窗口");
                        } else {
                            QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"click", "back"});
                            m_liveTelemetry = "← 后退 (侧键4)";
                            emit statusHint("三指左滑 -> 浏览器 / 文件管理器后退");
                        }
                    } else {
                        if (m_threeAltTab) {
                            QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"key", "04", "2b"});
                            m_liveTelemetry = "→ 下一窗口";
                            emit statusHint("三指右滑 -> Alt+Tab 切换下一窗口");
                        } else {
                            QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"click", "forward"});
                            m_liveTelemetry = "→ 前进 (侧键5)";
                            emit statusHint("三指右滑 -> 浏览器 / 文件管理器前进");
                        }
                    }
                }
            }
        }

        update();
    }

    int m_mouseFd = -1;
    int m_kbdFd = -1;
    bool m_hidReady = false;
    bool m_ctrlHeld = false;
    bool m_dragLocked = false;
    bool m_naturalScroll = true;
    bool m_threeAltTab = false;
    double m_sensMult = 1.0;

    bool m_inTouchSeq = false;
    bool m_multiLiftLock = false;
    GestureMode m_mode = ModeIdle;
    int m_maxFingers = 0;
    int m_prevCount = 0;
    double m_totalTravel = 0.0;
    QPointF m_startCentroid, m_lastCentroid;
    double m_startPinchDist = 0.0, m_lastPinchDist = 0.0;
    double m_accumX = 0.0, m_accumY = 0.0;
    double m_scrollVAcc = 0.0, m_scrollHAcc = 0.0, m_pinchAcc = 0.0;
    QElapsedTimer m_seqTimer;
    QElapsedTimer m_lastTapTimer;
    QPointF m_lastTapPos;
    QVector<FingerVis> m_fingers;
    QString m_liveTelemetry;

    // Physical mouse fallback state
    bool m_mouseFallback = false;
    bool m_fbMoved = false;
    QPointF m_fbPressPos, m_fbLastPos;
    QElapsedTimer m_fbTimer;
};

/* =========================================================================
 * Main Lumia 1020 Shell Window
 * ========================================================================= */
class LumiaShell : public QMainWindow {
    Q_OBJECT
public:
    explicit LumiaShell(QWidget *parent = nullptr) : QMainWindow(parent) {
        m_backlightPath = findBacklightPath();
        setWindowTitle("lumia-shell");
        setStyleSheet(R"(
            QMainWindow, QWidget {
                background-color: #000000;
                color: #F2F4F8;
                font-family: "WenQuanYi Zen Hei", "DejaVu Sans", sans-serif;
            }
            QScrollArea { border: none; background: #000000; }
            QScrollBar:vertical { width: 6px; background: #000000; }
            QScrollBar::handle:vertical { background: #2A2E38; border-radius: 3px; min-height: 40px; }
            QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }
            QPushButton {
                background-color: #14171F;
                color: #F2F4F8;
                border: 1px solid #2A303E;
                border-radius: 8px;
                padding: 14px 16px;
                font-size: 20px;
                font-weight: bold;
            }
            QPushButton:pressed {
                background-color: #00AEEF;
                color: #000000;
                border-color: #00AEEF;
            }
            QLineEdit {
                background-color: #10131A;
                color: #FFFFFF;
                border: 2px solid #2A3446;
                border-radius: 8px;
                padding: 12px 14px;
                font-size: 22px;
            }
            QLineEdit:focus { border-color: #00AEEF; }
            QListWidget {
                background-color: #0B0D12;
                border: 1px solid #222734;
                border-radius: 8px;
                font-size: 20px;
                padding: 4px;
            }
            QListWidget::item { padding: 14px 12px; border-bottom: 1px solid #181C26; }
            QListWidget::item:selected { background-color: #124191; color: #FFFFFF; }
            QSlider::groove:horizontal {
                height: 14px; background: #1C202A; border-radius: 7px;
            }
            QSlider::sub-page:horizontal {
                background: #00AEEF; border-radius: 7px;
            }
            QSlider::handle:horizontal {
                background: #FFFFFF; border: 3px solid #00AEEF;
                width: 34px; height: 34px; margin: -12px 0; border-radius: 19px;
            }
            QProgressBar {
                background: #141820; border: 1px solid #242A38; border-radius: 6px;
                height: 24px; text-align: right; color: #E8ECF2; font-size: 17px;
            }
            QProgressBar::chunk { background-color: #00AEEF; border-radius: 5px; }
        )");

        auto *root = new QWidget(this);
        auto *vbox = new QVBoxLayout(root);
        vbox->setContentsMargins(0, 0, 0, 0);
        vbox->setSpacing(0);

        m_statusBar = new StatusBar(root);
        vbox->addWidget(m_statusBar);

        m_stack = new QStackedWidget(root);
        m_stack->addWidget(buildHomePage());      // 0: Metro Live Tiles
        m_stack->addWidget(buildSettingsPage());  // 1: Quick Controls & Wi-Fi & Power
        m_stack->addWidget(buildTelemetryPage()); // 2: Hardware Dashboard
        m_stack->addWidget(buildToolHubPage());   // 3: Camera / Games Quick Hub
        m_stack->addWidget(buildUsbRescuePage()); // 4: USB ConfigFS Rescue Toolbox
        m_stack->addWidget(buildMusicPage());     // 5: Pure-Black Music Player + Bluetooth A2DP
        m_stack->addWidget(buildVideoPage());     // 6: Wayland AMOLED Video Cinema (mpv)
        m_stack->addWidget(buildGamesPage());     // 7: Adreno 225 Retro Gaming Hub (J2ME + RetroArch)
        vbox->addWidget(m_stack, 1);

        vbox->addWidget(buildDockBar());
        setCentralWidget(root);

        // Signal bridge for capacitive Home / Back keys
        if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_sig_fd) == 0) {
            auto *sn = new QSocketNotifier(g_sig_fd[1], QSocketNotifier::Read, this);
            connect(sn, &QSocketNotifier::activated, this, [this]() {
                char c = 0;
                if (::read(g_sig_fd[1], &c, 1) == 1) {
                    if (c == 'H' || c == 'B') {
                        switchPage(0);
                    }
                }
            });
            std::signal(SIGUSR1, posixSignalHandler);
            std::signal(SIGUSR2, posixSignalHandler);
        }

        // Live telemetry refresh (every 2s)
        m_timer = new QTimer(this);
        connect(m_timer, &QTimer::timeout, this, &LumiaShell::refreshTelemetry);
        m_timer->start(2000);

        // Music mpv IPC progress poll (450ms when playing)
        m_musicTimer = new QTimer(this);
        connect(m_musicTimer, &QTimer::timeout, this, &LumiaShell::pollMusicIpc);
        m_musicTimer->start(450);

        refreshIsoList();
        refreshMusicLibrary();
        refreshVideoLibrary();
        refreshGameLibrary();
        refreshAudioBtState();
        refreshTelemetry();
    }

    ~LumiaShell() override {
        stopMusic(true);
    }

    void openInitialPage(int pageIdx, int usbSubTab = 0, bool padFullscreen = false) {
        if (pageIdx >= 0 && pageIdx < m_stack->count()) {
            switchPage(pageIdx);
            if (pageIdx == 4) {
                switchUsbSubTab(usbSubTab);
                if (padFullscreen && m_btnPadFull) m_btnPadFull->setChecked(true);
            }
        }
    }

private slots:
    void switchPage(int idx) {
        m_stack->setCurrentIndex(idx);
        for (int i = 0; i < m_dockBtns.size(); ++i) {
            bool active = (i == idx);
            m_dockBtns[i]->setStyleSheet(active
                ? "background:#0E1B2B; color:#00AEEF; border:1px solid #00AEEF; border-radius:8px; font-size:19px; font-weight:bold; padding:10px 4px;"
                : "background:#08090C; color:#9BA4B4; border:1px solid #1C202B; border-radius:8px; font-size:19px; font-weight:bold; padding:10px 4px;");
        }
        if (idx == 4) {
            refreshIsoList();
            refreshUsbState();
        } else if (idx == 5) {
            refreshMusicLibrary();
            refreshAudioBtState();
        } else if (idx == 6) {
            refreshVideoLibrary();
            refreshAudioBtState();
        } else if (idx == 7) {
            refreshGameLibrary();
            refreshAudioBtState();
        }
        refreshTelemetry();
    }

    /* ================= Music / Bluetooth A2DP / Video Logic ================= */
    void refreshAudioBtState() {
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc](int, QProcess::ExitStatus) {
            QString out = QString::fromUtf8(proc->readAllStandardOutput());
            QString route = "speaker", btMac, btName;
            for (const QString &line : out.split('\n')) {
                if (line.startsWith("ROUTE=")) route = line.mid(6).trimmed();
                else if (line.startsWith("CONNECTED_MAC=")) btMac = line.mid(14).trimmed();
                else if (line.startsWith("CONNECTED_NAME=")) btName = line.mid(15).trimmed();
            }
            m_audioRoute = route;
            m_btConnMac = btMac;
            m_btConnName = btName;

            QString routeDesc = (route == "bt" && !btName.isEmpty())
                ? QString("蓝牙 A2DP (%1)").arg(btName)
                : QString("TFA9887 外放 (CoolFlux 保护)");
            QString btDesc = btName.isEmpty() ? "未连接蓝牙音频设备" : ("已连接: " + btName);

            if (m_lblAudioBanner) {
                m_lblAudioBanner->setText(QString("当前声音输出: %1\n蓝牙状态: %2").arg(routeDesc).arg(btDesc));
            }
            if (m_lblVideoRoute) {
                QString gpuTag = QFile::exists("/dev/dri/renderD128")
                    ? "Adreno 225 GLES 2.0 (FD220)" : "Wayland wlshm 2D (NEON)";
                m_lblVideoRoute->setText(QString("渲染: %1  |  音频: %2").arg(gpuTag).arg(routeDesc));
            }
            if (m_lblGameBanner) {
                QString gpuTag = QFile::exists("/dev/dri/renderD128")
                    ? "Adreno 225 GLES 2.0 (FD220)" : "SDL2 软件渲染";
                m_lblGameBanner->setText(QString("GPU 加速: %1  |  音频: %2\n核心: FreeJ2ME-Plus (.jar) · gpSP/mGBA · FCEUmm · Gambatte · bSNES · PSX")
                    .arg(gpuTag).arg(routeDesc));
            }
            auto styleOut = [](QPushButton *b, bool act) {
                if (!b) return;
                b->setStyleSheet(act
                    ? "QPushButton { background:#0E2438; color:#FFFFFF; border:2px solid #00AEEF; border-radius:8px; padding:10px 6px; font-size:17px; font-weight:bold; }"
                    : "QPushButton { background:#12161F; color:#AEB8C8; border:1px solid #262F40; border-radius:8px; padding:10px 6px; font-size:17px; font-weight:bold; }");
            };
            styleOut(m_btnOutSpeaker, route != "bt");
            styleOut(m_btnOutBt, route == "bt");
            proc->deleteLater();
        });
        proc->start("/bin/sh", {"-c",
            "echo ROUTE=$(/usr/local/bin/lumia-audio-route get 2>/dev/null || echo speaker); "
            "/usr/local/bin/lumia-bt-ctl status 2>/dev/null || true"});
    }

    void setAudioRoute(const QString &route) {
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc, route](int code, QProcess::ExitStatus) {
            if (code != 0) {
                if (m_lblBtLog) {
                    m_lblBtLog->setStyleSheet("font-size: 16px; color: #F0A30A;");
                    m_lblBtLog->setText("尚未连接蓝牙耳机/音箱：请先点击“蓝牙配对”扫描连接设备");
                }
                if (m_btPanel) m_btPanel->setVisible(true);
            } else {
                m_audioRoute = route;
                if (m_lblBtLog) {
                    m_lblBtLog->setStyleSheet("font-size: 16px; color: #30D158;");
                    m_lblBtLog->setText(route == "bt" ? "已切换声音输出 -> 蓝牙 A2DP 无线音频" : "已切换声音输出 -> TFA9887 机身外放");
                }
                // If music is currently playing, seamlessly restart current track on new output!
                if (m_musicProc && m_musicProc->state() == QProcess::Running && m_curTrackRow >= 0) {
                    playTrackRow(m_curTrackRow);
                }
            }
            proc->deleteLater();
            refreshAudioBtState();
        });
        proc->start("/usr/local/bin/lumia-audio-route", {"set", route});
    }

    void scanBluetooth(bool doScan) {
        if (!m_btList || m_btBusy) return;
        m_btBusy = true;
        if (m_lblBtLog) {
            m_lblBtLog->setStyleSheet("font-size: 16px; color: #00AEEF;");
            m_lblBtLog->setText(doScan ? "正在通过 WCN3660 蓝牙扫描附近耳机/音箱 (约 5 秒)..." : "正在刷新已配对蓝牙列表...");
        }
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc](int, QProcess::ExitStatus) {
            m_btBusy = false;
            m_btList->clear();
            QString out = QString::fromUtf8(proc->readAllStandardOutput());
            int cnt = 0;
            for (const QString &line : out.split('\n')) {
                QStringList cols = line.trimmed().split('|');
                if (cols.size() < 4) continue;
                QString mac = cols[0], name = cols[1];
                bool paired = (cols[2] == "1"), conn = (cols[3] == "1");
                QString tag = conn ? "[已连接]" : (paired ? "[已配对]" : "[发现]");
                auto *item = new QListWidgetItem(QString("%1  %2  (%3)").arg(tag).arg(name).arg(mac), m_btList);
                item->setData(Qt::UserRole, mac);
                cnt++;
            }
            if (cnt == 0) {
                auto *empty = new QListWidgetItem("(未发现蓝牙音频设备，请先开启耳机配对模式后再点扫描)", m_btList);
                empty->setFlags(Qt::NoItemFlags);
            } else {
                m_btList->setCurrentRow(0);
            }
            if (m_lblBtLog) {
                m_lblBtLog->setStyleSheet("font-size: 16px; color: #8EE6A8;");
                m_lblBtLog->setText(QString("蓝牙列表已更新：发现 %1 台设备").arg(cnt));
            }
            proc->deleteLater();
            refreshAudioBtState();
        });
        proc->start("/usr/local/bin/lumia-bt-ctl", doScan ? QStringList{"scan", "5"} : QStringList{"list"});
    }

    void btDeviceAction(const QString &action, const QString &desc) {
        if (!m_btList || m_btBusy) return;
        auto *cur = m_btList->currentItem();
        QString mac = cur ? cur->data(Qt::UserRole).toString() : QString();
        if (mac.isEmpty()) {
            if (m_lblBtLog) {
                m_lblBtLog->setStyleSheet("font-size: 16px; color: #F0A30A;");
                m_lblBtLog->setText("请先在列表中选中一台蓝牙设备");
            }
            return;
        }
        m_btBusy = true;
        if (m_lblBtLog) {
            m_lblBtLog->setStyleSheet("font-size: 16px; color: #F0A30A;");
            m_lblBtLog->setText(QString("正在%1 %2 ...").arg(desc).arg(mac));
        }
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc, desc, mac](int code, QProcess::ExitStatus) {
            m_btBusy = false;
            if (m_lblBtLog) {
                if (code == 0) {
                    m_lblBtLog->setStyleSheet("font-size: 16px; color: #30D158;");
                    m_lblBtLog->setText(QString("蓝牙%1成功: %2").arg(desc).arg(mac));
                } else {
                    m_lblBtLog->setStyleSheet("font-size: 16px; color: #FF453A;");
                    m_lblBtLog->setText(QString("蓝牙%1失败，请确保设备处于可配对状态后重试").arg(desc));
                }
            }
            proc->deleteLater();
            refreshAudioBtState();
            scanBluetooth(false);
        });
        proc->start("/usr/local/bin/lumia-bt-ctl", {action, mac});
    }

    void refreshMusicLibrary() {
        if (!m_musicList) return;
        QString curPath;
        if (auto *cur = m_musicList->currentItem())
            curPath = cur->data(Qt::UserRole).toString();
        m_musicList->clear();
        QDir dir("/srv/media/music");
        const QStringList exts = {"*.flac", "*.FLAC", "*.mp3", "*.MP3", "*.wav", "*.WAV",
                                  "*.ogg", "*.OGG", "*.opus", "*.OPUS", "*.m4a", "*.M4A", "*.aac", "*.AAC"};
        const auto files = dir.entryInfoList(exts, QDir::Files, QDir::Name);
        int restore = -1;
        for (int i = 0; i < files.size(); ++i) {
            const QFileInfo &fi = files[i];
            double mb = fi.size() / (1024.0 * 1024.0);
            QString sz = (mb >= 1.0) ? QString("%1 MB").arg(mb, 0, 'f', 1)
                                     : QString("%1 KB").arg(fi.size() / 1024);
            QString ext = fi.suffix().toUpper();
            auto *item = new QListWidgetItem(
                QString("[%1]  %2   (%3)").arg(ext).arg(fi.completeBaseName()).arg(sz), m_musicList);
            item->setData(Qt::UserRole, fi.absoluteFilePath());
            item->setData(Qt::UserRole + 1, ext);
            if (fi.absoluteFilePath() == curPath) restore = i;
        }
        if (files.isEmpty()) {
            auto *empty = new QListWidgetItem("(/srv/media/music/ 暂无音乐，可拷贝 FLAC/MP3/WAV 到该目录)", m_musicList);
            empty->setFlags(Qt::NoItemFlags);
        } else {
            m_musicList->setCurrentRow(restore >= 0 ? restore : 0);
        }
    }

    void stopMusic(bool silent = false) {
        m_musicManualStop = true;
        if (m_musicProc) {
            if (m_musicProc->state() != QProcess::NotRunning) {
                m_musicProc->terminate();
                if (!m_musicProc->waitForFinished(400))
                    m_musicProc->kill();
            }
            m_musicProc->deleteLater();
            m_musicProc = nullptr;
        }
        QFile::remove("/run/lumia-mpv.sock");
        QFile::remove("/run/lumia-music.pid");
        m_musicPaused = false;
        m_musicDur = 0.0;
        if (!silent) {
            if (m_btnMusicPlay) m_btnMusicPlay->setText("▶ 播放");
            if (m_sliderMusic) m_sliderMusic->setValue(0);
            if (m_lblTrackMeta) m_lblTrackMeta->setText("已停止  ·  点击下方曲目开始播放");
            if (m_tileMusic) m_tileMusic->setSubtitle("TFA9887 外放 / 蓝牙 A2DP");
        }
    }

    void playTrackRow(int row) {
        if (!m_musicList || row < 0 || row >= m_musicList->count()) return;
        auto *item = m_musicList->item(row);
        QString path = item ? item->data(Qt::UserRole).toString() : QString();
        if (path.isEmpty() || !QFile::exists(path)) return;

        stopMusic(true);
        m_musicManualStop = false;
        m_curTrackRow = row;
        m_musicList->setCurrentRow(row);
        m_curTrackName = QFileInfo(path).completeBaseName();
        m_curTrackExt = item->data(Qt::UserRole + 1).toString();
        m_musicPaused = false;
        m_musicDur = 0.0;

        if (m_lblTrackTitle) m_lblTrackTitle->setText(m_curTrackName);
        if (m_lblTrackMeta) m_lblTrackMeta->setText(QString("%1  ·  00:00 / --:--").arg(m_curTrackExt));
        if (m_btnMusicPlay) m_btnMusicPlay->setText("|| 暂停");
        if (m_tileMusic) m_tileMusic->setSubtitle("♪ " + m_curTrackName);

        QStringList args = {
            "--no-video", "--no-terminal", "--idle=no",
            "--input-ipc-server=/run/lumia-mpv.sock",
            QString("--volume=%1").arg(m_musicSoftVol)
        };
        if (m_audioRoute == "bt") {
            args << "--ao=alsa" << "--audio-device=alsa/bluealsa" << "--audio-buffer=0.4";
        } else {
            args << "--ao=alsa" << "--audio-device=alsa/hw:0,2"
                 << "--audio-channels=stereo" << "--audio-samplerate=48000"
                 << "--alsa-buffer-time=150000" << "--audio-buffer=0.4";
        }
        args << path;

        m_musicProc = new QProcess(this);
        connect(m_musicProc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this](int, QProcess::ExitStatus) {
            if (m_musicManualStop) return;
            QFile::remove("/run/lumia-mpv.sock");
            QFile::remove("/run/lumia-music.pid");
            if (m_musicLoopOne && m_curTrackRow >= 0) {
                QTimer::singleShot(150, this, [this]() { playTrackRow(m_curTrackRow); });
            } else if (m_musicList && m_musicList->count() > 0 && m_curTrackRow >= 0) {
                int next = (m_curTrackRow + 1) % m_musicList->count();
                if (next != 0 || m_musicList->count() > 1) {
                    QTimer::singleShot(150, this, [this, next]() { playTrackRow(next); });
                } else {
                    stopMusic(false);
                }
            } else {
                stopMusic(false);
            }
        });
        m_musicProc->start("/usr/bin/mpv", args);
        if (m_musicProc->waitForStarted(1000)) {
            writeString("/run/lumia-music.pid", QString::number(m_musicProc->processId()));
        }
    }

    void toggleMusicPause() {
        if (!m_musicProc || m_musicProc->state() != QProcess::Running) {
            int row = (m_musicList && m_musicList->currentRow() >= 0) ? m_musicList->currentRow() : 0;
            playTrackRow(row);
            return;
        }
        m_musicPaused = !m_musicPaused;
        mpvIpcQuery(m_musicPaused ? R"({"command":["set_property","pause",true]})"
                                  : R"({"command":["set_property","pause",false]})");
        if (m_btnMusicPlay) m_btnMusicPlay->setText(m_musicPaused ? "▶ 继续" : "|| 暂停");
    }

    void pollMusicIpc() {
        if (!m_musicProc || m_musicProc->state() != QProcess::Running) return;
        if (!QFile::exists("/run/lumia-mpv.sock")) return;

        QJsonObject rPos = mpvIpcQuery(R"({"command":["get_property","time-pos"]})");
        QJsonObject rDur = mpvIpcQuery(R"({"command":["get_property","duration"]})");
        if (rDur.value("error").toString() == "success")
            m_musicDur = rDur.value("data").toDouble();
        if (rPos.value("error").toString() == "success") {
            double pos = rPos.value("data").toDouble();
            if (m_lblTrackMeta) {
                QString st = m_musicPaused ? "已暂停" : "播放中";
                m_lblTrackMeta->setText(QString("%1 · %2  |  %3 / %4")
                    .arg(m_curTrackExt).arg(st).arg(fmtSec(pos)).arg(fmtSec(m_musicDur)));
            }
            if (m_sliderMusic && !m_sliderMusic->isSliderDown() && m_musicDur > 0.1) {
                int v = qBound(0, (int)(pos * 1000.0 / m_musicDur), 1000);
                m_sliderMusic->blockSignals(true);
                m_sliderMusic->setValue(v);
                m_sliderMusic->blockSignals(false);
            }
        }
    }

    void refreshVideoLibrary() {
        if (!m_videoList) return;
        QString curPath;
        if (auto *cur = m_videoList->currentItem())
            curPath = cur->data(Qt::UserRole).toString();
        m_videoList->clear();
        QDir dir("/srv/media/videos");
        const QStringList exts = {"*.mp4", "*.MP4", "*.mkv", "*.MKV", "*.webm", "*.WEBM",
                                  "*.avi", "*.AVI", "*.mov", "*.MOV", "*.ts", "*.TS", "*.m4v", "*.M4V"};
        const auto files = dir.entryInfoList(exts, QDir::Files, QDir::Name);
        int restore = -1;
        for (int i = 0; i < files.size(); ++i) {
            const QFileInfo &fi = files[i];
            double mb = fi.size() / (1024.0 * 1024.0);
            QString sz = (mb >= 1024.0) ? QString("%1 GB").arg(mb / 1024.0, 0, 'f', 2)
                                        : QString("%1 MB").arg(mb, 0, 'f', 1);
            auto *item = new QListWidgetItem(
                QString("[%1]  %2   (%3)").arg(fi.suffix().toUpper()).arg(fi.completeBaseName()).arg(sz), m_videoList);
            item->setData(Qt::UserRole, fi.absoluteFilePath());
            if (fi.absoluteFilePath() == curPath) restore = i;
        }
        if (files.isEmpty()) {
            auto *empty = new QListWidgetItem("(/srv/media/videos/ 暂无视频，可拷贝 MP4/MKV 到该目录)", m_videoList);
            empty->setFlags(Qt::NoItemFlags);
        } else {
            m_videoList->setCurrentRow(restore >= 0 ? restore : 0);
        }
    }

    void playSelectedVideo() {
        if (!m_videoList) return;
        auto *cur = m_videoList->currentItem();
        QString path = cur ? cur->data(Qt::UserRole).toString() : QString();
        if (path.isEmpty() || !QFile::exists(path)) {
            if (m_lblVideoLog) m_lblVideoLog->setText("请先选中一个本地视频文件");
            return;
        }
        stopMusic(false);
        QString orient = m_videoLandscape ? "landscape" : "portrait";
        QProcess::startDetached("/usr/local/bin/lumia-video-play", {path, orient});
        if (m_lblVideoLog) {
            m_lblVideoLog->setText(QString("正在启动全屏%1播放: %2")
                .arg(m_videoLandscape ? "横屏影院" : "竖屏极速")
                .arg(QFileInfo(path).fileName()));
        }
    }

    /* ================= Stage 3C: Adreno 225 Retro Gaming Hub ================= */
    static QString gameExtTag(const QString &ext) {
        if (ext == "jar" || ext == "jad") return "[J2ME]";
        if (ext == "gba")                 return "[GBA]";
        if (ext == "gb" || ext == "gbc")  return "[GBC]";
        if (ext == "nes" || ext == "fds") return "[FC]";
        if (ext == "sfc" || ext == "smc") return "[SFC]";
        if (ext == "chd" || ext == "pbp" || ext == "cue" || ext == "iso" || ext == "bin")
            return "[PS1]";
        return QString();
    }

    void refreshGameLibrary() {
        if (!m_gameList) return;
        QString curPath;
        if (auto *cur = m_gameList->currentItem())
            curPath = cur->data(Qt::UserRole).toString();
        m_gameList->clear();

        QDir base("/srv/media/games");
        if (!base.exists()) base.mkpath(".");

        struct GameEntry { QString tag; QString name; QString path; qint64 size; };
        QVector<GameEntry> entries;
        QDirIterator it("/srv/media/games", QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            QFileInfo fi = it.fileInfo();
            QString ext = fi.suffix().toLower();
            QString tag = gameExtTag(ext);
            if (tag.isEmpty()) continue;
            entries.append({tag, fi.fileName(), fi.absoluteFilePath(), fi.size()});
        }
        std::sort(entries.begin(), entries.end(), [](const GameEntry &a, const GameEntry &b) {
            if (a.tag != b.tag) return a.tag < b.tag;
            return a.name.toLower() < b.name.toLower();
        });

        int restore = -1;
        for (int i = 0; i < entries.size(); ++i) {
            const auto &e = entries[i];
            QString szStr = (e.size >= 1024 * 1024)
                ? QString::number(e.size / (1024.0 * 1024.0), 'f', 1) + " MB"
                : QString::number(qMax<qint64>(1, e.size / 1024)) + " KB";
            auto *item = new QListWidgetItem(
                QString("%1  %2  (%3)").arg(e.tag, e.name, szStr), m_gameList);
            item->setData(Qt::UserRole, e.path);
            if (e.path == curPath) restore = i;
        }
        if (entries.isEmpty()) {
            auto *empty = new QListWidgetItem(
                "(/srv/media/games/ 暂无 ROM，可拷入 .jar/.gba/.nes/.gbc/.sfc/.chd)", m_gameList);
            empty->setFlags(Qt::NoItemFlags);
        } else {
            m_gameList->setCurrentRow(restore >= 0 ? restore : 0);
        }
    }

    void launchBuiltinGame(const QString &coreId, const QString &title) {
        stopMusic(false);
        QString orient = m_gameLandscape ? "landscape" : "portrait";
        QProcess::startDetached("/usr/local/bin/lumia-game-play", {"--builtin", coreId, orient});
        if (m_lblGameLog) {
            m_lblGameLog->setText(QString("正在启动 %1（Adreno 225 GLES 2.0 · %2）...")
                .arg(title, m_gameLandscape ? "横屏" : "竖屏专属手柄"));
        }
    }

    void launchGamePath(const QString &path, const QString &label) {
        if (path.isEmpty() || !QFile::exists(path)) {
            if (m_lblGameLog) m_lblGameLog->setText("未找到游戏文件: " + path);
            return;
        }
        stopMusic(false);
        QString ext = QFileInfo(path).suffix().toLower();
        bool isJ2me = (ext == "jar" || ext == "jad");
        QString orient = (m_gameLandscape && !isJ2me) ? "landscape" : "portrait";
        QProcess::startDetached("/usr/local/bin/lumia-game-play", {path, orient});
        if (m_lblGameLog) {
            m_lblGameLog->setText(QString("正在启动 %1（%2）...")
                .arg(label, isJ2me ? "诺基亚经典 T9 键盘" : (m_gameLandscape ? "横屏模式" : "竖屏掌机模式")));
        }
    }

    void playSelectedGame() {
        if (!m_gameList) return;
        auto *cur = m_gameList->currentItem();
        QString path = cur ? cur->data(Qt::UserRole).toString() : QString();
        if (path.isEmpty() || !QFile::exists(path)) {
            if (m_lblGameLog) m_lblGameLog->setText("请先选中一个 ROM / .JAR 文件，或点上方快捷开玩。");
            return;
        }
        launchGamePath(path, QFileInfo(path).fileName());
    }

    void switchUsbSubTab(int subIdx) {
        if (!m_usbSubStack) return;
        subIdx = qBound(0, subIdx, 1);
        m_usbSubStack->setCurrentIndex(subIdx);
        for (int i = 0; i < m_usbTabBtns.size(); ++i) {
            bool act = (i == subIdx);
            m_usbTabBtns[i]->setStyleSheet(act
                ? "background:#124191; color:#FFFFFF; border:1px solid #3C86F0; border-radius:8px; font-size:19px; font-weight:bold; padding:11px 6px;"
                : "background:#0E1118; color:#9BA4B4; border:1px solid #222938; border-radius:8px; font-size:19px; font-weight:bold; padding:11px 6px;");
        }
        refreshUsbState();
    }

    static QString usbModeLabel(const QString &mode) {
        if (mode == "dev_hid")    return "调试 + 键鼠 (ECM+ACM+HID)";
        if (mode == "hid")        return "纯 USB 键鼠 (BIOS/PE)";
        if (mode == "iso_pure")   return "纯光驱/U盘引导";
        if (mode == "iso_rescue") return "装机盘 + 键鼠组合";
        if (mode == "rndis")      return "Windows 共享网卡 (RNDIS)";
        return "默认调试 (ECM+ACM)";
    }

    void refreshUsbState() {
        QString mode = "dev";
        QString img;
        QFile sf("/run/lumia-usb-state");
        if (sf.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QStringList lines = QString::fromUtf8(sf.readAll()).split('\n');
            if (!lines.isEmpty() && !lines[0].trimmed().isEmpty())
                mode = lines[0].trimmed();
            if (lines.size() > 1)
                img = lines[1].trimmed();
        }
        m_curUsbMode = mode;
        m_curUsbImg = img;

        bool kbdOk = QFile::exists("/dev/hidg0");
        bool mouseOk = QFile::exists("/dev/hidg1");
        if (m_touchpad) m_touchpad->setHidReady(mouseOk);

        QDir ud("/sys/class/udc");
        auto udcs = ud.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
        QString udcSt = udcs.isEmpty() ? "unknown"
            : readTrimmed("/sys/class/udc/" + udcs.first() + "/state", "unknown");

        QString imgShort = img.isEmpty() ? "无" : QFileInfo(img).fileName();
        QString hidStr = (kbdOk || mouseOk)
            ? QString("HID 就绪 (%1%2)").arg(kbdOk ? "键盘" : "").arg(mouseOk ? (kbdOk ? "+鼠标" : "鼠标") : "")
            : "HID 未启用";

        if (m_lblUsbBanner) {
            m_lblUsbBanner->setText(QString("当前模式: %1   |   链路: %2\n挂载镜像: %3   |   %4")
                .arg(usbModeLabel(mode)).arg(udcSt).arg(imgShort).arg(hidStr));
        }

        // Highlight the active mode button on Sub-Tab 0
        auto styleModeBtn = [&](QPushButton *b, const QString &key) {
            if (!b) return;
            bool act = (mode == key);
            b->setStyleSheet(act
                ? "background:#0E2438; color:#FFFFFF; border:2px solid #00AEEF; border-radius:8px; padding:10px 8px; font-size:19px; font-weight:bold;"
                : "background:#11141C; color:#C8D0DC; border:1px solid #262E3E; border-radius:8px; padding:10px 8px; font-size:19px; font-weight:bold;");
        };
        styleModeBtn(m_btnModeDevHid, "dev_hid");
        styleModeBtn(m_btnModeDev,    "dev");
        styleModeBtn(m_btnModeHid,    "hid");
        styleModeBtn(m_btnModeRndis,  "rndis");
    }

    void refreshIsoList() {
        if (!m_isoList) return;
        QString prevSel;
        if (auto *cur = m_isoList->currentItem())
            prevSel = cur->data(Qt::UserRole).toString();

        m_isoList->clear();
        QDir dir("/srv/usb-isos");
        const auto files = dir.entryInfoList({"*.iso", "*.ISO", "*.img", "*.IMG"}, QDir::Files, QDir::Name);
        int restoreRow = -1;
        for (int i = 0; i < files.size(); ++i) {
            const QFileInfo &fi = files[i];
            double mb = fi.size() / (1024.0 * 1024.0);
            QString szStr = (mb >= 1024.0)
                ? QString("%1 GB").arg(mb / 1024.0, 0, 'f', 2)
                : QString("%1 MB").arg(mb, 0, 'f', 1);
            bool isIso = fi.suffix().compare("iso", Qt::CaseInsensitive) == 0;
            QString label = QString("[%1]  %2   (%3)")
                .arg(isIso ? "光驱 ISO" : "U盘 IMG")
                .arg(fi.fileName())
                .arg(szStr);
            auto *item = new QListWidgetItem(label, m_isoList);
            item->setData(Qt::UserRole, fi.fileName());
            if (fi.fileName() == prevSel) restoreRow = i;
        }
        if (files.isEmpty()) {
            auto *empty = new QListWidgetItem("(/srv/usb-isos/ 暂无镜像，可点击下方“新建 32M 空盘”测试)", m_isoList);
            empty->setFlags(Qt::NoItemFlags);
        } else {
            m_isoList->setCurrentRow(restoreRow >= 0 ? restoreRow : 0);
        }
    }

    void applyUsbMode(const QStringList &args, const QString &desc) {
        if (m_usbBusy) return;
        m_usbBusy = true;
        if (m_lblUsbLog) {
            m_lblUsbLog->setStyleSheet("font-size: 18px; color: #F0A30A;");
            m_lblUsbLog->setText("正在切换 USB 外设角色: " + desc + " ...");
        }
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc, desc](int exitCode, QProcess::ExitStatus) {
            m_usbBusy = false;
            QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
            if (m_lblUsbLog) {
                if (exitCode == 0) {
                    m_lblUsbLog->setStyleSheet("font-size: 18px; color: #30D158;");
                    m_lblUsbLog->setText("切换成功: " + desc + "（电脑端将自动重新枚举设备）");
                } else {
                    m_lblUsbLog->setStyleSheet("font-size: 18px; color: #FF453A;");
                    m_lblUsbLog->setText("切换失败: " + (err.isEmpty() ? QString("exit %1").arg(exitCode) : err));
                }
            }
            proc->deleteLater();
            refreshUsbState();
            refreshTelemetry();
        });
        proc->start("/usr/local/bin/lumia-usb-mode", args);
    }

    void createBlankImg() {
        if (m_usbBusy) return;
        m_usbBusy = true;
        QString name = QString("lumia_udisk_%1.img").arg(QDateTime::currentDateTime().toString("HHmmss"));
        if (m_lblUsbLog) {
            m_lblUsbLog->setStyleSheet("font-size: 18px; color: #F0A30A;");
            m_lblUsbLog->setText("正在创建 32 MB FAT32 空白 U 盘镜像: " + name + " ...");
        }
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc, name](int exitCode, QProcess::ExitStatus) {
            m_usbBusy = false;
            if (m_lblUsbLog) {
                if (exitCode == 0) {
                    m_lblUsbLog->setStyleSheet("font-size: 18px; color: #30D158;");
                    m_lblUsbLog->setText("已创建可读写 U 盘镜像: /srv/usb-isos/" + name);
                } else {
                    m_lblUsbLog->setStyleSheet("font-size: 18px; color: #FF453A;");
                    m_lblUsbLog->setText("创建镜像失败 (exit " + QString::number(exitCode) + ")");
                }
            }
            proc->deleteLater();
            refreshIsoList();
            refreshTelemetry();
        });
        proc->start("/usr/local/bin/lumia-usb-mode", {"mkimg", name, "32"});
    }

    void sendHidKey(const QString &modHex, const QString &codeHex, const QString &label,
                    int repeat = 1, int intervalMs = 120) {
        if (!QFile::exists("/dev/hidg0")) {
            if (m_lblHidHint) {
                m_lblHidHint->setStyleSheet("font-size: 17px; color: #F0A30A;");
                m_lblHidHint->setText("未检测到 /dev/hidg0，请先切到“调试+键鼠”、“纯键鼠”或“装机盘+键鼠”");
            }
            return;
        }
        QStringList args = {"key", modHex, codeHex};
        if (repeat > 1) args << QString::number(repeat) << QString::number(intervalMs);
        QProcess::startDetached("/usr/local/bin/lumia-hid-send", args);
        if (m_lblHidHint) {
            m_lblHidHint->setStyleSheet("font-size: 17px; color: #30D158;");
            m_lblHidHint->setText(repeat > 1
                ? QString("正在向电脑连按 %1 次 [%2]（约 %3 秒）...").arg(repeat).arg(label).arg((repeat * (intervalMs + 48)) / 1000.0, 0, 'f', 1)
                : QString("已向电脑发送按键: [%1]").arg(label));
        }
    }

    void sendHidText(bool withEnter) {
        if (!m_hidTextEdit) return;
        QString txt = m_hidTextEdit->text();
        if (txt.isEmpty() && !withEnter) return;
        if (!QFile::exists("/dev/hidg0")) {
            if (m_lblHidHint) {
                m_lblHidHint->setStyleSheet("font-size: 17px; color: #F0A30A;");
                m_lblHidHint->setText("未检测到 /dev/hidg0，请先开启 HID 键鼠模式");
            }
            return;
        }
        QString payload = withEnter ? (txt + "\n") : txt;
        QProcess::startDetached("/usr/local/bin/lumia-hid-send", {"text", payload});
        if (m_lblHidHint) {
            m_lblHidHint->setStyleSheet("font-size: 17px; color: #30D158;");
            m_lblHidHint->setText(QString("正在模拟键盘输入: \"%1\"%2").arg(txt).arg(withEnter ? " + Enter" : ""));
        }
        m_hidTextEdit->clear();
    }

    void refreshTelemetry() {
        SysSnapshot s = sampleSystem();
        m_statusBar->updateSnapshot(s);
        refreshUsbState();

        // Update home live tiles
        m_tileHw->setSubtitle(QString("CPU %1°C · 电量 %2% · 余 %3G")
            .arg(s.maxSocTempC).arg(s.batCap >= 0 ? s.batCap : 0).arg(s.xfsFreeGb, 0, 'f', 1));
        QString usbSub;
        if (!m_curUsbImg.isEmpty()) {
            usbSub = QString("当前: %1 · %2").arg(usbModeLabel(m_curUsbMode)).arg(QFileInfo(m_curUsbImg).fileName());
        } else {
            usbSub = QString("当前: %1 · XFS 剩 %2 GB").arg(usbModeLabel(m_curUsbMode)).arg(s.xfsFreeGb, 0, 'f', 1);
        }
        m_tileUsb->setSubtitle(usbSub);
        if (m_lblIsoSpace) {
            m_lblIsoSpace->setText(QString("XFS 剩余 %1 GB").arg(s.xfsFreeGb, 0, 'f', 1));
        }

        // Update telemetry page
        m_lblBatDetail->setText(QString("电池: %1% (%2, %3 mV)   |   USB VBUS: %4 (%5 mV)")
            .arg(s.batCap).arg(s.batStatus).arg(s.batMv)
            .arg(s.usbOnline ? "已接入" : "已断开").arg(s.usbMv));
        m_lblSysInfo->setText(QString("内核: Linux %1  |  运行: %2  |  Wi-Fi: %3  |  蓝牙: %4")
            .arg(s.kernelStr).arg(s.uptimeStr)
            .arg(s.wifiUp ? "已连" : "待机").arg(s.btReady ? "就绪" : "关闭"));

        if (s.ramTotalMb > 0) {
            int pct = qBound(0, (int)(s.ramUsedMb * 100.0 / s.ramTotalMb), 100);
            m_barRam->setValue(pct);
            m_barRam->setFormat(QString("内存: %1 / %2 MB (%3%)")
                .arg((int)s.ramUsedMb).arg((int)s.ramTotalMb).arg(pct));
        }
        if (s.xfsTotalGb > 0) {
            int pct = qBound(0, (int)(s.xfsUsedGb * 100.0 / s.xfsTotalGb), 100);
            m_barXfs->setValue(pct);
            m_barXfs->setFormat(QString("16G XFS: 已用 %1G / 总计 %2G (剩 %3G)")
                .arg(s.xfsUsedGb, 0, 'f', 2).arg(s.xfsTotalGb, 0, 'f', 1).arg(s.xfsFreeGb, 0, 'f', 1));
        }

        // Update thermal bars
        for (int i = 0; i < m_thermalBars.size() && i < s.thermals.size(); ++i) {
            auto [name, deg] = s.thermals[i];
            int v = qBound(0, (int)deg, 100);
            m_thermalBars[i]->setValue(v);
            m_thermalBars[i]->setFormat(QString("%1: %2°C").arg(name).arg(deg, 0, 'f', 1));
            QString chunkCol = (deg >= 70.0) ? "#FF453A" : (deg >= 55.0 ? "#F0A30A" : "#30D158");
            m_thermalBars[i]->setStyleSheet(QString(
                "QProgressBar { background:#10131A; border:1px solid #222736; border-radius:6px; height:28px; font-size:18px; color:#FFFFFF; text-align:center; }"
                "QProgressBar::chunk { background:%1; border-radius:5px; }").arg(chunkCol));
        }
    }

    void scanWifi() {
        m_lblWifiStatus->setText("正在扫描 2.4G / 5G Wi-Fi 热点...");
        m_wifiList->clear();
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc](int, QProcess::ExitStatus) {
            QString out = QString::fromUtf8(proc->readAllStandardOutput());
            QStringList seen;
            for (const QString &line : out.split('\n')) {
                QString t = line.trimmed();
                if (t.startsWith("SSID:")) {
                    QString ssid = t.mid(5).trimmed();
                    if (!ssid.isEmpty() && !seen.contains(ssid)) {
                        seen << ssid;
                        m_wifiList->addItem(ssid);
                    }
                }
            }
            m_lblWifiStatus->setText(seen.isEmpty() ? "未扫描到热点（可先点开关重启 wlan0）"
                                                    : QString("扫描完成：发现 %1 个热点，点选输入密码连接").arg(seen.size()));
            proc->deleteLater();
        });
        proc->start("/bin/sh", {"-c", "ip link set wlan0 up 2>/dev/null; iw dev wlan0 scan 2>/dev/null | grep -E 'SSID:'"});
    }

    void connectWifi() {
        auto *item = m_wifiList->currentItem();
        if (!item) {
            m_lblWifiStatus->setText("请先在上方列表点选一个 Wi-Fi 热点");
            return;
        }
        QString ssid = item->text();
        QString psk = m_wifiPass->text();
        m_lblWifiStatus->setText("正在连接 " + ssid + " ...");

        QFile f("/etc/wpa_supplicant.conf");
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream ts(&f);
            ts << "ctrl_interface=/run/wpa_supplicant\n";
            ts << "network={\n  ssid=\"" << ssid << "\"\n";
            if (psk.isEmpty()) ts << "  key_mgmt=NONE\n";
            else ts << "  psk=\"" << psk << "\"\n";
            ts << "}\n";
            f.close();
        }
        auto *proc = new QProcess(this);
        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, proc, ssid](int, QProcess::ExitStatus) {
            QString ip = QString::fromUtf8(proc->readAllStandardOutput()).trimmed();
            m_lblWifiStatus->setText(ip.isEmpty()
                ? ("已尝试连接 " + ssid + "，等待 DHCP 获取 IP...")
                : ("已连上 " + ssid + "  IP: " + ip));
            proc->deleteLater();
            refreshTelemetry();
        });
        proc->start("/bin/sh", {"-c",
            "killall wpa_supplicant udhcpc 2>/dev/null; ip link set wlan0 up; "
            "wpa_supplicant -B -i wlan0 -c /etc/wpa_supplicant.conf >/dev/null 2>&1; "
            "sleep 3; udhcpc -i wlan0 -q -n -t 4 >/dev/null 2>&1; "
            "ip -4 addr show wlan0 | awk '/inet /{print $2}' | head -n1"});
    }

private:
    QScrollArea *makeScrollWrap(QWidget *inner) {
        auto *sa = new QScrollArea();
        sa->setWidgetResizable(true);
        sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        sa->setWidget(inner);
        QScroller::grabGesture(sa->viewport(), QScroller::LeftMouseButtonGesture);
        return sa;
    }

    QWidget *buildHomePage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(20, 14, 20, 20);
        vb->setSpacing(14);

        // Lumia signature header
        auto *hdr = new QLabel("Lumia 1020");
        hdr->setStyleSheet("font-size: 42px; font-weight: bold; color: #FFFFFF;");
        auto *sub = new QLabel("Mainline Linux 6.12 LTS  ·  PureView 41MP");
        sub->setStyleSheet("font-size: 18px; color: #F0A30A; margin-bottom: 4px;");
        auto *bar = new QFrame();
        bar->setFixedHeight(3);
        bar->setStyleSheet("background: qlineargradient(x1:0,y1:0,x2:1,y2:0, stop:0 #F0A30A, stop:0.5 #00AEEF, stop:1 #000000);");
        vb->addWidget(hdr);
        vb->addWidget(sub);
        vb->addWidget(bar);

        // Hero Tile 1: PureView 41MP Camera
        m_tileCam = new MetroTile("PureView 41MP 相机",
            "Galileo2 · LC898111A OIS · Mansell 氙气灯就绪",
            QColor("#F0A30A"), MetroTile::Camera, true);
        connect(m_tileCam, &MetroTile::clicked, this, [this]() { openToolHub("camera"); });
        vb->addWidget(m_tileCam);

        // Hero Tile 2: USB Gadget Toolbox
        m_tileUsb = new MetroTile("USB 万能装机盒",
            "ConfigFS · ISO 引导盘 + 键鼠 HID + RNDIS",
            QColor("#124191"), MetroTile::Usb, true);
        connect(m_tileUsb, &MetroTile::clicked, this, [this]() { switchPage(4); });
        vb->addWidget(m_tileUsb);

        // 2x3 Metro Grid
        auto *grid = new QGridLayout();
        grid->setSpacing(14);

        m_tileMusic  = new MetroTile("音乐播放", "TFA9887 外放 / 蓝牙 A2DP", QColor("#00AEEF"), MetroTile::Music);
        auto *tVideo = new MetroTile("视频播放", "AMOLED 影院 · mpv wlshm", QColor("#00A859"), MetroTile::Video);
        auto *tGames = new MetroTile("怀旧游戏", "J2ME · GBA · FC · Adreno 225", QColor("#D80073"), MetroTile::Games);
        auto *tTerm  = new MetroTile("终端 (foot)", "Wayland 命令行", QColor("#5C6B82"), MetroTile::Terminal);
        auto *tSet   = new MetroTile("快捷设置", "亮度·音量·Wi-Fi·电源", QColor("#0097A7"), MetroTile::Settings);
        m_tileHw     = new MetroTile("硬件监控", "6 路测温 · PM8921", QColor("#7B4DFF"), MetroTile::Hardware);

        connect(m_tileMusic, &MetroTile::clicked, this, [this]() { switchPage(5); });
        connect(tVideo, &MetroTile::clicked, this, [this]() { switchPage(6); });
        connect(tGames, &MetroTile::clicked, this, [this]() { switchPage(7); });
        connect(tTerm,  &MetroTile::clicked, this, []() {
            QProcess::startDetached("/usr/bin/foot", {});
        });
        connect(tSet,   &MetroTile::clicked, this, [this]() { switchPage(1); });
        connect(m_tileHw, &MetroTile::clicked, this, [this]() { switchPage(2); });

        grid->addWidget(m_tileMusic, 0, 0);
        grid->addWidget(tVideo,   0, 1);
        grid->addWidget(tGames,   1, 0);
        grid->addWidget(tTerm,    1, 1);
        grid->addWidget(tSet,     2, 0);
        grid->addWidget(m_tileHw, 2, 1);
        vb->addLayout(grid);
        vb->addStretch(1);

        return makeScrollWrap(page);
    }

    QWidget *buildSettingsPage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(20, 14, 20, 24);
        vb->setSpacing(16);

        auto *title = new QLabel("快捷设置与连接");
        title->setStyleSheet("font-size: 34px; font-weight: bold; color: #00AEEF;");
        vb->addWidget(title);

        // 1. AMOLED Brightness
        int curBri = readTrimmed(m_backlightPath, "140").toInt();
        if (curBri < 10) curBri = 140;
        m_lblBri = new QLabel(QString("AMOLED 屏幕亮度: %1 / 255").arg(curBri));
        m_lblBri->setStyleSheet("font-size: 21px; font-weight: bold;");
        auto *sBri = new QSlider(Qt::Horizontal);
        sBri->setRange(10, 255);
        sBri->setValue(curBri);
        connect(sBri, &QSlider::valueChanged, this, [this](int v) {
            writeString(m_backlightPath, QString::number(v));
            m_lblBri->setText(QString("AMOLED 屏幕亮度: %1 / 255").arg(v));
        });
        auto *briRow = new QHBoxLayout();
        for (auto [lbl, val] : QVector<QPair<QString,int>>{{"夜间 25", 25}, {"舒适 120", 120}, {"户外 255", 255}}) {
            auto *b = new QPushButton(lbl);
            connect(b, &QPushButton::clicked, this, [sBri, val]() { sBri->setValue(val); });
            briRow->addWidget(b);
        }
        vb->addWidget(m_lblBri);
        vb->addWidget(sBri);
        vb->addLayout(briRow);

        // 2. TFA9887 CoolFlux Speaker Volume
        m_lblVol = new QLabel("TFA9887 外放音量 (CoolFlux 保护): 227");
        m_lblVol->setStyleSheet("font-size: 21px; font-weight: bold; margin-top: 8px;");
        auto *sVol = new QSlider(Qt::Horizontal);
        sVol->setRange(185, 240);
        sVol->setValue(227);
        connect(sVol, &QSlider::valueChanged, this, [this](int v) {
            m_lblVol->setText(QString("TFA9887 外放音量 (CoolFlux 保护): %1").arg(v));
            QProcess::startDetached("/usr/bin/amixer", {"-c", "0", "cset", "name=Speaker Playback Volume", QString::number(v)});
        });
        auto *volRow = new QHBoxLayout();
        auto *btnRing = new QPushButton("试听 7230 铃声");
        auto *btnMute = new QPushButton("静音");
        connect(btnRing, &QPushButton::clicked, this, []() {
            QProcess::startDetached("/usr/bin/aplay", {"-q", "-D", "hw:0,2", "-B", "100000", "-F", "25000", "/usr/share/lumia/nokia-startup.wav"});
        });
        connect(btnMute, &QPushButton::clicked, this, [sVol]() { sVol->setValue(185); });
        volRow->addWidget(btnRing);
        volRow->addWidget(btnMute);
        vb->addWidget(m_lblVol);
        vb->addWidget(sVol);
        vb->addLayout(volRow);

        // 3. Hardware Quick Toggles (Torch + OSK + Screen Sleep)
        auto *hwRow = new QHBoxLayout();
        m_btnTorch = new QPushButton("手电筒: 关");
        m_btnTorch->setCheckable(true);
        connect(m_btnTorch, &QPushButton::toggled, this, [this](bool on) {
            writeString("/sys/class/leds/nokia-eos:flash/brightness", on ? "1" : "0");
            m_btnTorch->setText(on ? "手电筒: 开 (LED)" : "手电筒: 关");
            m_btnTorch->setStyleSheet(on ? "background:#F0A30A; color:#000000; border-color:#F0A30A;" : "");
        });
        auto *btnOsk = new QPushButton("触屏键盘");
        connect(btnOsk, &QPushButton::clicked, this, []() {
            QProcess::startDetached("/usr/local/bin/lumia-osk-toggle", {});
        });
        auto *btnSleep = new QPushButton("立即熄屏");
        connect(btnSleep, &QPushButton::clicked, this, []() {
            QProcess::startDetached("/usr/local/bin/lumia-screen-toggle", {});
        });
        hwRow->addWidget(m_btnTorch);
        hwRow->addWidget(btnOsk);
        hwRow->addWidget(btnSleep);
        vb->addLayout(hwRow);

        // 4. Wi-Fi Manager
        auto *wfHdr = new QLabel("WCN3660 2.4G / 5G Wi-Fi");
        wfHdr->setStyleSheet("font-size: 22px; font-weight: bold; color: #00AEEF; margin-top: 10px;");
        m_lblWifiStatus = new QLabel("点击下方按钮扫描附近热点");
        m_lblWifiStatus->setStyleSheet("font-size: 18px; color: #AAB2C0;");
        m_wifiList = new QListWidget();
        m_wifiList->setFixedHeight(210);
        m_wifiPass = new QLineEdit();
        m_wifiPass->setPlaceholderText("输入 Wi-Fi 密码（点底部“键盘”弹出输入法）");
        m_wifiPass->setEchoMode(QLineEdit::Password);

        auto *wfRow = new QHBoxLayout();
        auto *btnScan = new QPushButton("扫描热点");
        auto *btnConn = new QPushButton("连接选中 Wi-Fi");
        btnConn->setStyleSheet("background:#124191; border-color:#2667C9;");
        connect(btnScan, &QPushButton::clicked, this, &LumiaShell::scanWifi);
        connect(btnConn, &QPushButton::clicked, this, &LumiaShell::connectWifi);
        wfRow->addWidget(btnScan);
        wfRow->addWidget(btnConn);

        vb->addWidget(wfHdr);
        vb->addWidget(m_lblWifiStatus);
        vb->addWidget(m_wifiList);
        vb->addWidget(m_wifiPass);
        vb->addLayout(wfRow);

        // 5. Safe XFS Power Controls
        auto *pwrHdr = new QLabel("电源控制（自动 sync + 只读挂载保护 XFS）");
        pwrHdr->setStyleSheet("font-size: 20px; font-weight: bold; color: #F0A30A; margin-top: 10px;");
        auto *pwrRow = new QHBoxLayout();
        auto *btnReb = new QPushButton("安全重启");
        auto *btnOff = new QPushButton("安全关机");
        auto *btnUnplug = new QPushButton("拔线自动关机");
        btnOff->setStyleSheet("background:#591218; border-color:#A8242E;");
        connect(btnReb, &QPushButton::clicked, this, []() {
            QProcess::startDetached("/bin/sh", {"-c", "sync; mount -o remount,ro / 2>/dev/null; /sbin/reboot -f"});
        });
        connect(btnOff, &QPushButton::clicked, this, []() {
            QProcess::startDetached("/bin/sh", {"-c", "sync; mount -o remount,ro / 2>/dev/null; /sbin/poweroff -f"});
        });
        connect(btnUnplug, &QPushButton::clicked, this, [btnUnplug]() {
            btnUnplug->setText("已布防: 拔线即关");
            btnUnplug->setStyleSheet("background:#F0A30A; color:#000000;");
            QProcess::startDetached("/bin/sh", {"-c",
                "while [ \"$(cat /sys/class/power_supply/pm8921-usb/online 2>/dev/null)\" = \"1\" ]; do sleep 1; done; "
                "sleep 1; sync; mount -o remount,ro / 2>/dev/null; /sbin/poweroff -f"});
        });
        pwrRow->addWidget(btnReb);
        pwrRow->addWidget(btnOff);
        pwrRow->addWidget(btnUnplug);
        vb->addWidget(pwrHdr);
        vb->addLayout(pwrRow);
        vb->addStretch(1);

        return makeScrollWrap(page);
    }

    QWidget *buildTelemetryPage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(20, 14, 20, 24);
        vb->setSpacing(14);

        auto *title = new QLabel("MSM8960 · PM8921 硬件监控");
        title->setStyleSheet("font-size: 32px; font-weight: bold; color: #7B4DFF;");
        vb->addWidget(title);

        m_lblSysInfo = new QLabel("正在采集...");
        m_lblSysInfo->setStyleSheet("font-size: 19px; color: #C4CCD8; background:#0D1017; padding:12px; border-radius:8px; border:1px solid #222838;");
        m_lblSysInfo->setWordWrap(true);
        vb->addWidget(m_lblSysInfo);

        m_lblBatDetail = new QLabel("正在读取 PM8921 XOADC...");
        m_lblBatDetail->setStyleSheet("font-size: 20px; color: #30D158; background:#0B1410; padding:12px; border-radius:8px; border:1px solid #1E3A28;");
        m_lblBatDetail->setWordWrap(true);
        vb->addWidget(m_lblBatDetail);

        auto *tHdr = new QLabel("6 路芯片与电池实时温度 (QFPROM + TSENS)");
        tHdr->setStyleSheet("font-size: 21px; font-weight: bold; margin-top: 6px;");
        vb->addWidget(tHdr);

        for (int i = 0; i < 6; ++i) {
            auto *bar = new QProgressBar();
            bar->setRange(0, 100);
            bar->setValue(0);
            m_thermalBars.append(bar);
            vb->addWidget(bar);
        }

        auto *mHdr = new QLabel("内存与原生 16 GiB XFS v5 根分区");
        mHdr->setStyleSheet("font-size: 21px; font-weight: bold; margin-top: 8px;");
        vb->addWidget(mHdr);

        m_barRam = new QProgressBar();
        m_barRam->setRange(0, 100);
        m_barXfs = new QProgressBar();
        m_barXfs->setRange(0, 100);
        vb->addWidget(m_barRam);
        vb->addWidget(m_barXfs);

        auto *drv = new QLabel(
            "已加载硬件栈:\n"
            "• 显示: MDP4 + DSI0 Samsung Tanya 768×1280 AMOLED (60 Hz)\n"
            "• 触控/按键: Synaptics F12 10点触控 + F1A 前置三电容键\n"
            "• 音频: ADSP Q6 + SLIMbus WCD9310 + TFA9887 CoolFlux 功放\n"
            "• 无线: WCN3660 2.4/5 GHz Wi-Fi + Bluetooth 4.0\n"
            "• 影像: Galileo2 41MP + LC898111A OIS + Mansell 氙气/LED");
        drv->setStyleSheet("font-size: 18px; color: #9EA7B8; background:#0B0D12; padding:14px; border-radius:8px; border:1px solid #1E2330; line-height:140%;");
        drv->setWordWrap(true);
        vb->addWidget(drv);
        vb->addStretch(1);

        return makeScrollWrap(page);
    }

    QWidget *buildToolHubPage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(22, 18, 22, 24);
        vb->setSpacing(16);

        m_hubTitle = new QLabel("模块工具箱");
        m_hubTitle->setStyleSheet("font-size: 34px; font-weight: bold; color: #F0A30A;");
        m_hubDesc = new QLabel();
        m_hubDesc->setStyleSheet("font-size: 21px; color: #D4DBE6; background:#0E1118; padding:18px; border-radius:10px; border:1px solid #242B3A;");
        m_hubDesc->setWordWrap(true);

        m_hubAction1 = new QPushButton("执行操作");
        m_hubAction1->setStyleSheet("background:#124191; border-color:#2A6CD4; padding:18px;");
        m_hubAction2 = new QPushButton("打开终端调试");
        auto *btnBack = new QPushButton("← 返回 Lumia 磁贴主屏");

        connect(m_hubAction1, &QPushButton::clicked, this, [this]() {
            if (m_hubMode == "music") {
                QProcess::startDetached("/usr/bin/aplay", {"-q", "-D", "hw:0,2", "-B", "100000", "-F", "25000", "/usr/share/lumia/nokia-startup.wav"});
                m_hubStatus->setText("正在通过 TFA9887 CoolFlux 外放播放诺基亚 7230 开机铃声...");
            } else if (m_hubMode == "camera") {
                bool on = (readTrimmed("/sys/class/leds/nokia-eos:flash/brightness", "0") != "0");
                writeString("/sys/class/leds/nokia-eos:flash/brightness", on ? "0" : "1");
                m_hubStatus->setText(on ? "Mansell AF-LED 对焦灯已关闭" : "Mansell AF-LED 对焦灯已点亮（安全连续模式）");
            } else if (m_hubMode == "usb") {
                QString fn = readTrimmed("/sys/kernel/config/usb_gadget/lumia1020/UDC", "none");
                m_hubStatus->setText("当前 UDC: " + fn + " | 组合模式: CDC-ECM (172.16.42.1) + CDC-ACM (/dev/ttyACM0)\n阶段 2 即将上线: 一键切 ISO 装机 U 盘 + USB 键鼠 HID！");
            } else {
                QProcess::startDetached("/usr/bin/foot", {});
            }
        });
        connect(m_hubAction2, &QPushButton::clicked, this, []() {
            QProcess::startDetached("/usr/bin/foot", {});
        });
        connect(btnBack, &QPushButton::clicked, this, [this]() { switchPage(0); });

        m_hubStatus = new QLabel();
        m_hubStatus->setStyleSheet("font-size: 19px; color: #30D158;");
        m_hubStatus->setWordWrap(true);

        vb->addWidget(m_hubTitle);
        vb->addWidget(m_hubDesc);
        vb->addWidget(m_hubAction1);
        vb->addWidget(m_hubAction2);
        vb->addWidget(m_hubStatus);
        vb->addStretch(1);
        vb->addWidget(btnBack);
        return page;
    }

    void openToolHub(const QString &mode) {
        m_hubMode = mode;
        m_hubStatus->clear();
        if (mode == "camera") {
            m_hubTitle->setText("PureView 41MP 相机");
            m_hubTitle->setStyleSheet("font-size: 34px; font-weight: bold; color: #F0A30A;");
            m_hubDesc->setText("底层全链路已实测打通：\n• Galileo2 41.5 MP RAW10 (7728×5368)\n• LC898111A 滚珠 OIS 光学防抖\n• Mansell 氙气闪光灯 + AF-LED 辅助灯\n• 侧边两段式物理快门键\n\n阶段 4 将在此接入实时取景与一键 41MP/JPG 直出相机界面。");
            m_hubAction1->setText("测试点亮 / 关闭 Mansell 对焦灯");
        } else if (mode == "usb") {
            m_hubTitle->setText("USB 万能装机盒 (ConfigFS)");
            m_hubTitle->setStyleSheet("font-size: 34px; font-weight: bold; color: #00AEEF;");
            m_hubDesc->setText("已具备 16 GiB 原生 XFS 镜像存储空间与内核 ConfigFS 复合外设栈。\n\n阶段 2 即将解锁：\n• Mass Storage: 挂载 Windows/PE/Linux ISO 变可启动装机 U 盘\n• USB HID: 触屏变电脑有线键鼠 + 一键进 BIOS 快捷键宏\n• RNDIS / ECM / ACM: 共享网卡与串口调试");
            m_hubAction1->setText("读取当前 USB Gadget 实时状态");
        } else if (mode == "music") {
            m_hubTitle->setText("音乐播放器");
            m_hubTitle->setStyleSheet("font-size: 34px; font-weight: bold; color: #00AEEF;");
            m_hubDesc->setText("当前音频通路：\n• TFA9887 CoolFlux 保护外放 (hw:0,2) 已就绪\n• WCN3660 蓝牙 4.0 (hci0) 已就绪\n\n阶段 3 将补通 3.5 mm 耳机口路由、BlueZ A2DP 蓝牙音箱与本地曲库播放。");
            m_hubAction1->setText("外放试听经典 7230 开机铃声");
        } else if (mode == "video") {
            m_hubTitle->setText("视频播放器 (mpv)");
            m_hubTitle->setStyleSheet("font-size: 34px; font-weight: bold; color: #00A859;");
            m_hubDesc->setText("阶段 3 将安装配置 Wayland 原生 mpv（ARMv7 NEON 优化），支持 768×1280 AMOLED 满屏流畅播放本地与网络 720p H.264 视频。");
            m_hubAction1->setText("打开终端");
        } else {
            m_hubTitle->setText("怀旧游戏机 (Java J2ME & 掌机)");
            m_hubTitle->setStyleSheet("font-size: 34px; font-weight: bold; color: #D80073;");
            m_hubDesc->setText("阶段 3 将集成 FreeJ2ME (Java ME 怀旧游戏) 与 RetroArch (GBA/FC/SFC/PS1)，支持触屏九宫格与机身物理键映射。");
            m_hubAction1->setText("打开终端");
        }
        m_stack->setCurrentIndex(3);
    }

    QWidget *buildUsbRescuePage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(16, 10, 16, 10);
        vb->setSpacing(10);

        // Header row
        auto *hdrRow = new QHBoxLayout();
        auto *title = new QLabel("USB 万能装机盒");
        title->setStyleSheet("font-size: 30px; font-weight: bold; color: #00AEEF;");
        auto *btnBack = new QPushButton("← 主屏");
        btnBack->setFixedWidth(124);
        btnBack->setStyleSheet("background:#11151E; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:8px 10px; font-size:18px; font-weight:bold;");
        connect(btnBack, &QPushButton::clicked, this, [this]() { switchPage(0); });
        hdrRow->addWidget(title, 1);
        hdrRow->addWidget(btnBack);
        vb->addLayout(hdrRow);

        // Live status banner
        m_lblUsbBanner = new QLabel("正在读取 ConfigFS USB 外设状态...");
        m_lblUsbBanner->setStyleSheet(
            "font-size: 18px; color: #D8E6F8; background:#0A1220; "
            "padding: 10px 12px; border-radius: 8px; border: 1px solid #1C3558;");
        m_lblUsbBanner->setWordWrap(true);
        vb->addWidget(m_lblUsbBanner);

        // 2-Tab segmented bar (isolates scrollable ISO/Mode list from non-scrolling AMOLED Touchpad!)
        auto *tabRow = new QHBoxLayout();
        tabRow->setSpacing(10);
        auto *btnTab0 = new QPushButton("装机镜像与外设模式");
        auto *btnTab1 = new QPushButton("触控鼠标与 BIOS 键盘");
        m_usbTabBtns = {btnTab0, btnTab1};
        connect(btnTab0, &QPushButton::clicked, this, [this]() { switchUsbSubTab(0); });
        connect(btnTab1, &QPushButton::clicked, this, [this]() { switchUsbSubTab(1); });
        tabRow->addWidget(btnTab0, 1);
        tabRow->addWidget(btnTab1, 1);
        vb->addLayout(tabRow);

        m_usbSubStack = new QStackedWidget();
        m_usbSubStack->addWidget(buildUsbModeTab());
        m_usbSubStack->addWidget(buildUsbHidTab());
        vb->addWidget(m_usbSubStack, 1);

        switchUsbSubTab(0);
        return page;
    }

    QWidget *buildUsbModeTab() {
        auto *inner = new QWidget();
        auto *vb = new QVBoxLayout(inner);
        vb->setContentsMargins(2, 6, 2, 16);
        vb->setSpacing(12);

        // Section 1: ISO / IMG Library
        auto *isoHdrRow = new QHBoxLayout();
        auto *isoHdr = new QLabel("装机镜像库 (/srv/usb-isos/)");
        isoHdr->setStyleSheet("font-size: 21px; font-weight: bold; color: #FFFFFF;");
        m_lblIsoSpace = new QLabel("XFS 剩余 -- GB");
        m_lblIsoSpace->setStyleSheet("font-size: 17px; color: #8FA0B8;");
        isoHdrRow->addWidget(isoHdr, 1);
        isoHdrRow->addWidget(m_lblIsoSpace);
        vb->addLayout(isoHdrRow);

        m_isoList = new QListWidget();
        m_isoList->setFixedHeight(176);
        vb->addWidget(m_isoList);

        // ISO utility buttons
        auto *isoUtilRow = new QHBoxLayout();
        isoUtilRow->setSpacing(8);
        auto *btnRefresh = new QPushButton("刷新列表");
        auto *btnMkImg   = new QPushButton("新建 32M 空盘");
        m_btnIsoRo       = new QPushButton("只读保护: 关");
        m_btnIsoRo->setCheckable(true);
        const QString utilStyle = "background:#141822; color:#E2E8F0; border:1px solid #2A3242; border-radius:8px; padding:11px 6px; font-size:18px; font-weight:bold;";
        btnRefresh->setStyleSheet(utilStyle);
        btnMkImg->setStyleSheet(utilStyle);
        m_btnIsoRo->setStyleSheet(utilStyle);
        connect(btnRefresh, &QPushButton::clicked, this, [this]() {
            refreshIsoList();
            if (m_lblUsbLog) {
                m_lblUsbLog->setStyleSheet("font-size: 18px; color: #00AEEF;");
                m_lblUsbLog->setText("已重新扫描 /srv/usb-isos/");
            }
        });
        connect(btnMkImg, &QPushButton::clicked, this, &LumiaShell::createBlankImg);
        connect(m_btnIsoRo, &QPushButton::toggled, this, [this, utilStyle](bool on) {
            m_btnIsoRo->setText(on ? "只读保护: 开" : "只读保护: 关");
            m_btnIsoRo->setStyleSheet(on
                ? "background:#3D2906; color:#FFD270; border:1px solid #F0A30A; border-radius:8px; padding:11px 6px; font-size:18px; font-weight:bold;"
                : utilStyle);
        });
        isoUtilRow->addWidget(btnRefresh, 1);
        isoUtilRow->addWidget(btnMkImg, 1);
        isoUtilRow->addWidget(m_btnIsoRo, 1);
        vb->addLayout(isoUtilRow);

        // Primary ISO boot mount actions
        auto *mountRow = new QHBoxLayout();
        mountRow->setSpacing(10);
        auto *btnIsoPure = new QPushButton("纯光驱 / U 盘引导\n(BIOS 兼容性最佳)");
        btnIsoPure->setMinimumHeight(74);
        btnIsoPure->setStyleSheet(
            "background:#124191; color:#FFFFFF; border:1px solid #3A82F6; "
            "border-radius:8px; padding:10px 8px; font-size:19px; font-weight:bold;");
        auto *btnIsoRescue = new QPushButton("装机盘 + 键鼠组合\n(启动盘 + 触控遥控)");
        btnIsoRescue->setMinimumHeight(74);
        btnIsoRescue->setStyleSheet(
            "background:#4E3208; color:#FFE08A; border:1px solid #F0A30A; "
            "border-radius:8px; padding:10px 8px; font-size:19px; font-weight:bold;");

        auto mountSelected = [this](const QString &modeName, const QString &label) {
            auto *cur = m_isoList ? m_isoList->currentItem() : nullptr;
            QString fname = cur ? cur->data(Qt::UserRole).toString() : QString();
            if (fname.isEmpty()) {
                if (m_lblUsbLog) {
                    m_lblUsbLog->setStyleSheet("font-size: 18px; color: #F0A30A;");
                    m_lblUsbLog->setText("请先在镜像列表中选中一个 .iso 或 .img 文件");
                }
                return;
            }
            QString rwArg = (m_btnIsoRo && m_btnIsoRo->isChecked()) ? "ro" : "rw";
            applyUsbMode({modeName, fname, rwArg}, label + " (" + fname + ")");
        };
        connect(btnIsoPure,   &QPushButton::clicked, this, [mountSelected]() { mountSelected("iso_pure",   "纯引导盘"); });
        connect(btnIsoRescue, &QPushButton::clicked, this, [mountSelected]() { mountSelected("iso_rescue", "装机盘+键鼠"); });
        mountRow->addWidget(btnIsoPure, 1);
        mountRow->addWidget(btnIsoRescue, 1);
        vb->addLayout(mountRow);

        // Section 2: One-Tap USB Persona Switcher (2x2 Grid)
        auto *modeHdr = new QLabel("一键切换 USB 外设角色");
        modeHdr->setStyleSheet("font-size: 21px; font-weight: bold; color: #FFFFFF; margin-top: 6px;");
        vb->addWidget(modeHdr);

        auto *grid = new QGridLayout();
        grid->setSpacing(10);
        m_btnModeDevHid = new QPushButton("调试 + 键鼠 (推荐)\nECM · ACM · HID");
        m_btnModeDev    = new QPushButton("默认调试模式\nECM · ACM");
        m_btnModeHid    = new QPushButton("纯 USB 键鼠\nBIOS / PE 救砖");
        m_btnModeRndis  = new QPushButton("Win 共享网卡\n免驱 RNDIS + NAT");
        for (auto *b : {m_btnModeDevHid, m_btnModeDev, m_btnModeHid, m_btnModeRndis})
            b->setMinimumHeight(74);

        connect(m_btnModeDevHid, &QPushButton::clicked, this, [this]() { applyUsbMode({"dev_hid"},        "调试+键鼠 (ECM+ACM+HID)"); });
        connect(m_btnModeDev,    &QPushButton::clicked, this, [this]() { applyUsbMode({"dev"},            "默认调试 (ECM+ACM)"); });
        connect(m_btnModeHid,    &QPushButton::clicked, this, [this]() { applyUsbMode({"hid"},            "纯 USB 键鼠 (BIOS/PE)"); });
        connect(m_btnModeRndis,  &QPushButton::clicked, this, [this]() { applyUsbMode({"rndis", "tether"}, "Windows 免驱 RNDIS 网卡"); });

        grid->addWidget(m_btnModeDevHid, 0, 0);
        grid->addWidget(m_btnModeDev,    0, 1);
        grid->addWidget(m_btnModeHid,    1, 0);
        grid->addWidget(m_btnModeRndis,  1, 1);
        vb->addLayout(grid);

        m_lblUsbLog = new QLabel("就绪：可将 Windows/PE/Linux .iso 文件放入 /srv/usb-isos/ 后一键挂载引导。");
        m_lblUsbLog->setStyleSheet("font-size: 18px; color: #8FA0B8;");
        m_lblUsbLog->setWordWrap(true);
        vb->addWidget(m_lblUsbLog);

        auto *tip = new QLabel(
            "说明: .iso 自动模拟只读 USB 光驱，.img 模拟 U 盘；切到“纯引导盘/纯键鼠”后会暂时断开 USB 调试网口，装机完毕直接在本机点击“调试 + 键鼠”即可秒恢复。");
        tip->setStyleSheet("font-size: 16px; color: #7C889C; background:#0A0C12; padding:10px 12px; border-radius:8px; border:1px solid #1C2130;");
        tip->setWordWrap(true);
        vb->addWidget(tip);
        vb->addStretch(1);

        return makeScrollWrap(inner);
    }

    QWidget *buildUsbHidTab() {
        auto *tab = new QWidget();
        auto *vb = new QVBoxLayout(tab);
        vb->setContentsMargins(0, 4, 0, 2);
        vb->setSpacing(7);

        auto makeKeyBtn = [](const QString &txt, const QString &style, int h) {
            auto *b = new QPushButton(txt);
            b->setMinimumHeight(h);
            b->setStyleSheet(style);
            return b;
        };

        const QString sBios = "QPushButton { background:#2E1E08; color:#FFD270; border:1px solid #B87B14; border-radius:8px; padding:6px 4px; font-size:17px; font-weight:bold; } QPushButton:pressed { background:#F0A30A; color:#000000; }";
        const QString sKey  = "QPushButton { background:#141822; color:#F2F4F8; border:1px solid #2A3346; border-radius:8px; padding:6px 4px; font-size:17px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; border-color:#00AEEF; }";
        const QString sBlue = "QPushButton { background:#124191; color:#FFFFFF; border:1px solid #3C86F0; border-radius:8px; padding:6px 4px; font-size:17px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; }";
        const QString sRed  = "QPushButton { background:#4A141A; color:#FFB0B8; border:1px solid #B82E3B; border-radius:8px; padding:6px 4px; font-size:17px; font-weight:bold; } QPushButton:pressed { background:#FF453A; color:#000000; }";
        const QString sTool = "QPushButton { background:#0D121C; color:#A8B6CA; border:1px solid #232D3F; border-radius:7px; padding:5px 4px; font-size:15px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; }";
        const QString sToolOn = "QPushButton { background:#0E263D; color:#7CE0FF; border:1px solid #00AEEF; border-radius:7px; padding:5px 4px; font-size:15px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; }";

        // Collapsible BIOS & Keyboard Panel (hidden in Fullscreen Giant Trackpad Mode!)
        m_hidKbdPanel = new QWidget();
        auto *kvb = new QVBoxLayout(m_hidKbdPanel);
        kvb->setContentsMargins(0, 0, 0, 0);
        kvb->setSpacing(7);

        // Row 1: BIOS / Boot Menu Key-Mash Macros
        auto *r1 = new QHBoxLayout();
        r1->setSpacing(7);
        auto *bF2  = makeKeyBtn("连按 F2",  sBios, 46);
        auto *bDel = makeKeyBtn("连按 Del", sBios, 46);
        auto *bF12 = makeKeyBtn("连按 F12", sBios, 46);
        auto *bEsc = makeKeyBtn("ESC",      sKey,  46);
        connect(bF2,  &QPushButton::clicked, this, [this]() { sendHidKey("00", "3b", "F2",  15, 180); });
        connect(bDel, &QPushButton::clicked, this, [this]() { sendHidKey("00", "4c", "Del", 15, 180); });
        connect(bF12, &QPushButton::clicked, this, [this]() { sendHidKey("00", "45", "F12", 15, 180); });
        connect(bEsc, &QPushButton::clicked, this, [this]() { sendHidKey("00", "29", "ESC"); });
        r1->addWidget(bF2,  1);
        r1->addWidget(bDel, 1);
        r1->addWidget(bF12, 1);
        r1->addWidget(bEsc, 1);
        kvb->addLayout(r1);

        // Row 2: Arrows + Enter
        auto *r2 = new QHBoxLayout();
        r2->setSpacing(7);
        auto *bLeft  = makeKeyBtn("←",     sKey,  44);
        auto *bUp    = makeKeyBtn("↑",     sKey,  44);
        auto *bDown  = makeKeyBtn("↓",     sKey,  44);
        auto *bRight = makeKeyBtn("→",     sKey,  44);
        auto *bEnter = makeKeyBtn("Enter", sBlue, 44);
        connect(bLeft,  &QPushButton::clicked, this, [this]() { sendHidKey("00", "50", "←"); });
        connect(bUp,    &QPushButton::clicked, this, [this]() { sendHidKey("00", "52", "↑"); });
        connect(bDown,  &QPushButton::clicked, this, [this]() { sendHidKey("00", "51", "↓"); });
        connect(bRight, &QPushButton::clicked, this, [this]() { sendHidKey("00", "4f", "→"); });
        connect(bEnter, &QPushButton::clicked, this, [this]() { sendHidKey("00", "28", "Enter"); });
        r2->addWidget(bLeft,  1);
        r2->addWidget(bUp,    1);
        r2->addWidget(bDown,  1);
        r2->addWidget(bRight, 1);
        r2->addWidget(bEnter, 2);
        kvb->addLayout(r2);

        // Row 3: System & OS-Install Combo Keys
        auto *r3 = new QHBoxLayout();
        r3->setSpacing(7);
        auto *bTab = makeKeyBtn("Tab",          sKey, 44);
        auto *bBs  = makeKeyBtn("退格",         sKey, 44);
        auto *bSpc = makeKeyBtn("空格",         sKey, 44);
        auto *bWin = makeKeyBtn("Win",          sKey, 44);
        auto *bCad = makeKeyBtn("Ctrl+Alt+Del", sRed, 44);
        connect(bTab, &QPushButton::clicked, this, [this]() { sendHidKey("00", "2b", "Tab"); });
        connect(bBs,  &QPushButton::clicked, this, [this]() { sendHidKey("00", "2a", "Backspace"); });
        connect(bSpc, &QPushButton::clicked, this, [this]() { sendHidKey("00", "2c", "Space"); });
        connect(bWin, &QPushButton::clicked, this, [this]() { sendHidKey("08", "00", "Win"); });
        connect(bCad, &QPushButton::clicked, this, [this]() { sendHidKey("05", "4c", "Ctrl+Alt+Del"); });
        r3->addWidget(bTab, 1);
        r3->addWidget(bBs,  1);
        r3->addWidget(bSpc, 1);
        r3->addWidget(bWin, 1);
        r3->addWidget(bCad, 2);
        kvb->addLayout(r3);

        // Row 4: Text-to-PC Typing Bar
        auto *r4 = new QHBoxLayout();
        r4->setSpacing(7);
        m_hidTextEdit = new QLineEdit();
        m_hidTextEdit->setPlaceholderText("输入命令/密码发给电脑（点底部“键盘”）");
        m_hidTextEdit->setStyleSheet(
            "background:#10131A; color:#FFFFFF; border:2px solid #2A3446; "
            "border-radius:8px; padding:6px 10px; font-size:18px;");
        auto *bSend    = makeKeyBtn("输入",  sKey,  46);
        auto *bSendEnt = makeKeyBtn("输入↵", sBlue, 46);
        bSend->setFixedWidth(86);
        bSendEnt->setFixedWidth(100);
        connect(bSend,    &QPushButton::clicked, this, [this]() { sendHidText(false); });
        connect(bSendEnt, &QPushButton::clicked, this, [this]() { sendHidText(true); });
        connect(m_hidTextEdit, &QLineEdit::returnPressed, this, [this]() { sendHidText(true); });
        r4->addWidget(m_hidTextEdit, 1);
        r4->addWidget(bSend);
        r4->addWidget(bSendEnt);
        kvb->addLayout(r4);

        vb->addWidget(m_hidKbdPanel);

        // Trackpad Pro Mini Control Strip (4 compact pills)
        auto *tbRow = new QHBoxLayout();
        tbRow->setSpacing(6);
        m_btnPadFull = makeKeyBtn("全屏触控板", sTool, 40);
        m_btnPadFull->setCheckable(true);
        auto *bNat = makeKeyBtn("自然滚: 开", sToolOn, 40);
        bNat->setCheckable(true);
        bNat->setChecked(true);
        auto *bSens = makeKeyBtn("速度: 标准", sTool, 40);
        auto *bThree = makeKeyBtn("三指: 后退前进", sTool, 40);
        bThree->setCheckable(true);

        tbRow->addWidget(m_btnPadFull, 1);
        tbRow->addWidget(bNat,         1);
        tbRow->addWidget(bSens,        1);
        tbRow->addWidget(bThree,       1);
        vb->addLayout(tbRow);

        // Row 5: Large 10-Point Multi-Touch AMOLED Trackpad (zero scroll conflict!)
        m_touchpad = new HidTouchpad();
        connect(m_touchpad, &HidTouchpad::statusHint, this, [this](const QString &msg) {
            if (m_lblHidHint) {
                m_lblHidHint->setStyleSheet("font-size: 16px; color: #00AEEF;");
                m_lblHidHint->setText(msg);
            }
        });
        connect(m_touchpad, &HidTouchpad::toggleFullscreenRequested, this, [this]() {
            if (m_btnPadFull) m_btnPadFull->toggle();
        });
        vb->addWidget(m_touchpad, 1);

        // Wire Pro Toolbar controls
        connect(m_btnPadFull, &QPushButton::toggled, this, [this, sTool, sToolOn](bool fs) {
            if (m_hidKbdPanel) m_hidKbdPanel->setVisible(!fs);
            m_btnPadFull->setText(fs ? "展开 BIOS 键" : "全屏触控板");
            m_btnPadFull->setStyleSheet(fs ? sToolOn : sTool);
        });
        connect(bNat, &QPushButton::toggled, this, [this, bNat, sTool, sToolOn](bool nat) {
            bNat->setText(nat ? "自然滚: 开" : "自然滚: 关");
            bNat->setStyleSheet(nat ? sToolOn : sTool);
            if (m_touchpad) m_touchpad->setNaturalScroll(nat);
        });
        connect(bSens, &QPushButton::clicked, this, [this, bSens]() {
            m_padSensIdx = (m_padSensIdx + 1) % 3;
            static const double kMults[3] = { 0.72, 1.0, 1.45 };
            static const char *kNames[3]  = { "速度: 精细", "速度: 标准", "速度: 极速" };
            bSens->setText(kNames[m_padSensIdx]);
            if (m_touchpad) m_touchpad->setSensitivity(kMults[m_padSensIdx]);
        });
        connect(bThree, &QPushButton::toggled, this, [this, bThree, sTool, sToolOn](bool altTab) {
            bThree->setText(altTab ? "三指: Alt+Tab" : "三指: 后退前进");
            bThree->setStyleSheet(altTab ? sToolOn : sTool);
            if (m_touchpad) m_touchpad->setThreeFingerAltTab(altTab);
        });

        // Row 6: Left / Drag-Lock / Middle / Right Mouse Buttons
        auto *r6 = new QHBoxLayout();
        r6->setSpacing(7);
        auto *bL    = makeKeyBtn("左键",   sKey, 54);
        auto *bDrag = makeKeyBtn("拖拽锁", sKey, 54);
        bDrag->setCheckable(true);
        auto *bM    = makeKeyBtn("中键",   sKey, 54);
        auto *bR    = makeKeyBtn("右键",   sKey, 54);

        auto sendMouseCmd = [this](const QStringList &args, const QString &desc) {
            if (!QFile::exists("/dev/hidg1")) {
                if (m_lblHidHint) {
                    m_lblHidHint->setStyleSheet("font-size: 16px; color: #F0A30A;");
                    m_lblHidHint->setText("未检测到 /dev/hidg1，请先开启 HID 键鼠模式");
                }
                return;
            }
            QProcess::startDetached("/usr/local/bin/lumia-hid-send", args);
            if (m_lblHidHint) {
                m_lblHidHint->setStyleSheet("font-size: 16px; color: #30D158;");
                m_lblHidHint->setText("已发送鼠标操作: " + desc);
            }
        };
        connect(bL, &QPushButton::clicked, this, [sendMouseCmd]() { sendMouseCmd({"click", "left"},   "左键单击"); });
        connect(bM, &QPushButton::clicked, this, [sendMouseCmd]() { sendMouseCmd({"click", "middle"}, "中键单击"); });
        connect(bR, &QPushButton::clicked, this, [sendMouseCmd]() { sendMouseCmd({"click", "right"},  "右键单击"); });
        connect(bDrag, &QPushButton::toggled, this, [this, bDrag, sKey](bool on) {
            bDrag->setText(on ? "拖拽中 ●" : "拖拽锁");
            bDrag->setStyleSheet(on
                ? "QPushButton { background:#113A22; color:#7BFFAA; border:2px solid #30D158; border-radius:8px; padding:6px 4px; font-size:17px; font-weight:bold; }"
                : sKey);
            if (m_touchpad) m_touchpad->setDragLocked(on);
        });
        connect(m_touchpad, &HidTouchpad::dragLockChanged, this, [bDrag](bool on) {
            bDrag->setChecked(on);
        });

        r6->addWidget(bL,    2);
        r6->addWidget(bDrag, 1);
        r6->addWidget(bM,    1);
        r6->addWidget(bR,    2);
        vb->addLayout(r6);

        m_lblHidHint = new QLabel("就绪：支持 1/2/3/4 指原生多点触控（双指滚轮/捏合缩放/三指切窗/四指全屏）。");
        m_lblHidHint->setStyleSheet("font-size: 15px; color: #8FA0B8;");
        vb->addWidget(m_lblHidHint);

        return tab;
    }

    QWidget *buildMusicPage() {
        auto *inner = new QWidget();
        auto *vb = new QVBoxLayout(inner);
        vb->setContentsMargins(16, 10, 16, 18);
        vb->setSpacing(11);

        // Header
        auto *hdrRow = new QHBoxLayout();
        auto *title = new QLabel("音乐播放 · 蓝牙音频");
        title->setStyleSheet("font-size: 30px; font-weight: bold; color: #00AEEF;");
        auto *btnBack = new QPushButton("← 主屏");
        btnBack->setFixedWidth(124);
        btnBack->setStyleSheet("background:#11151E; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:8px 10px; font-size:18px; font-weight:bold;");
        connect(btnBack, &QPushButton::clicked, this, [this]() { switchPage(0); });
        hdrRow->addWidget(title, 1);
        hdrRow->addWidget(btnBack);
        vb->addLayout(hdrRow);

        // Audio Output Status Banner
        m_lblAudioBanner = new QLabel("当前声音输出: TFA9887 外放 (CoolFlux 保护)\n蓝牙状态: 检测中...");
        m_lblAudioBanner->setStyleSheet(
            "font-size: 17px; color: #D8E8F8; background:#09131E; "
            "padding: 10px 12px; border-radius: 8px; border: 1px solid #1C3552;");
        m_lblAudioBanner->setWordWrap(true);
        vb->addWidget(m_lblAudioBanner);

        // Output Route + Collapsible BT Pair Row
        auto *outRow = new QHBoxLayout();
        outRow->setSpacing(8);
        m_btnOutSpeaker = new QPushButton("机身外放");
        m_btnOutBt      = new QPushButton("蓝牙 A2DP");
        auto *btnBtMgr  = new QPushButton("蓝牙配对 ▾");
        btnBtMgr->setCheckable(true);
        btnBtMgr->setStyleSheet("QPushButton { background:#131926; color:#9BC8FF; border:1px solid #2C4166; border-radius:8px; padding:10px 6px; font-size:17px; font-weight:bold; }");
        connect(m_btnOutSpeaker, &QPushButton::clicked, this, [this]() { setAudioRoute("speaker"); });
        connect(m_btnOutBt,      &QPushButton::clicked, this, [this]() { setAudioRoute("bt"); });
        connect(btnBtMgr, &QPushButton::toggled, this, [this, btnBtMgr](bool open) {
            if (m_btPanel) m_btPanel->setVisible(open);
            btnBtMgr->setText(open ? "收起蓝牙 ▴" : "蓝牙配对 ▾");
            if (open) scanBluetooth(false);
        });
        outRow->addWidget(m_btnOutSpeaker, 1);
        outRow->addWidget(m_btnOutBt,      1);
        outRow->addWidget(btnBtMgr,        1);
        vb->addLayout(outRow);

        // Inline Collapsible Bluetooth A2DP Manager
        m_btPanel = new QWidget();
        m_btPanel->setVisible(false);
        m_btPanel->setStyleSheet("background:#080D16; border:1px solid #1E3252; border-radius:10px;");
        auto *bvb = new QVBoxLayout(m_btPanel);
        bvb->setContentsMargins(10, 10, 10, 10);
        bvb->setSpacing(8);

        auto *btTip = new QLabel("WCN3660 蓝牙 4.0 · BlueALSA A2DP 立体声音频");
        btTip->setStyleSheet("font-size: 16px; font-weight: bold; color: #7CE0FF; border:none;");
        bvb->addWidget(btTip);

        m_btList = new QListWidget();
        m_btList->setFixedHeight(145);
        bvb->addWidget(m_btList);

        auto *btBtns = new QHBoxLayout();
        btBtns->setSpacing(6);
        const QString sBtBtn = "QPushButton { background:#121824; color:#E8F0FA; border:1px solid #2C3952; border-radius:7px; padding:9px 4px; font-size:16px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; }";
        auto *bScan = new QPushButton("扫描 5s");
        auto *bConn = new QPushButton("配对连接");
        auto *bDisc = new QPushButton("断开");
        auto *bDel  = new QPushButton("删除");
        bScan->setStyleSheet(sBtBtn);
        bConn->setStyleSheet("QPushButton { background:#124191; color:#FFFFFF; border:1px solid #3C86F0; border-radius:7px; padding:9px 4px; font-size:16px; font-weight:bold; }");
        bDisc->setStyleSheet(sBtBtn);
        bDel->setStyleSheet("QPushButton { background:#3D1218; color:#FFB0B8; border:1px solid #8A2630; border-radius:7px; padding:9px 4px; font-size:16px; font-weight:bold; }");
        connect(bScan, &QPushButton::clicked, this, [this]() { scanBluetooth(true); });
        connect(bConn, &QPushButton::clicked, this, [this]() { btDeviceAction("connect", "连接"); });
        connect(bDisc, &QPushButton::clicked, this, [this]() { btDeviceAction("disconnect", "断开"); });
        connect(bDel,  &QPushButton::clicked, this, [this]() { btDeviceAction("forget", "删除"); });
        btBtns->addWidget(bScan, 1);
        btBtns->addWidget(bConn, 1);
        btBtns->addWidget(bDisc, 1);
        btBtns->addWidget(bDel,  1);
        bvb->addLayout(btBtns);

        m_lblBtLog = new QLabel("提示：先让蓝牙耳机/音箱进入配对模式，再点“扫描 5s” -> “配对连接”。");
        m_lblBtLog->setStyleSheet("font-size: 15px; color: #8FA0B8; border:none;");
        m_lblBtLog->setWordWrap(true);
        bvb->addWidget(m_lblBtLog);
        vb->addWidget(m_btPanel);

        // Now Playing AMOLED Card
        auto *npCard = new QFrame();
        npCard->setStyleSheet("QFrame { background:#0A0E16; border:1px solid #1E2A3D; border-radius:12px; }");
        auto *npvb = new QVBoxLayout(npCard);
        npvb->setContentsMargins(14, 14, 14, 14);
        npvb->setSpacing(10);

        m_lblTrackTitle = new QLabel("尚未播放曲目");
        m_lblTrackTitle->setStyleSheet("font-size: 24px; font-weight: bold; color: #FFFFFF; border:none; background:transparent;");
        m_lblTrackTitle->setWordWrap(true);
        m_lblTrackMeta = new QLabel("点击下方曲库即可播放 FLAC / MP3 / WAV / OGG");
        m_lblTrackMeta->setStyleSheet("font-size: 17px; color: #00AEEF; border:none; background:transparent;");

        m_sliderMusic = new QSlider(Qt::Horizontal);
        m_sliderMusic->setRange(0, 1000);
        m_sliderMusic->setValue(0);
        m_sliderMusic->setStyleSheet("background:transparent; border:none;");
        connect(m_sliderMusic, &QSlider::sliderReleased, this, [this]() {
            if (m_musicDur > 0.1) {
                double target = (m_sliderMusic->value() / 1000.0) * m_musicDur;
                mpvIpcQuery(QString(R"({"command":["seek",%1,"absolute"]})").arg(target, 0, 'f', 2).toUtf8());
            }
        });

        // Big thumb transport bar
        auto *ctlRow = new QHBoxLayout();
        ctlRow->setSpacing(8);
        const QString sCtl = "QPushButton { background:#141A24; color:#F2F4F8; border:1px solid #2A3448; border-radius:9px; padding:12px 6px; font-size:18px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; }";
        auto *bPrev = new QPushButton("|< 上一首");
        m_btnMusicPlay = new QPushButton("▶ 播放");
        auto *bStop = new QPushButton("■ 停止");
        auto *bNext = new QPushButton("下一首 >|");
        bPrev->setStyleSheet(sCtl);
        m_btnMusicPlay->setStyleSheet("QPushButton { background:#0088C8; color:#FFFFFF; border:1px solid #2CC8FF; border-radius:9px; padding:12px 6px; font-size:20px; font-weight:bold; } QPushButton:pressed { background:#00AEEF; color:#000000; }");
        bStop->setStyleSheet(sCtl);
        bNext->setStyleSheet(sCtl);

        connect(bPrev, &QPushButton::clicked, this, [this]() {
            if (!m_musicList || m_musicList->count() == 0) return;
            int r = (m_curTrackRow > 0) ? (m_curTrackRow - 1) : (m_musicList->count() - 1);
            playTrackRow(r);
        });
        connect(m_btnMusicPlay, &QPushButton::clicked, this, &LumiaShell::toggleMusicPause);
        connect(bStop, &QPushButton::clicked, this, [this]() { stopMusic(false); });
        connect(bNext, &QPushButton::clicked, this, [this]() {
            if (!m_musicList || m_musicList->count() == 0) return;
            int r = (m_curTrackRow + 1) % m_musicList->count();
            playTrackRow(r);
        });
        ctlRow->addWidget(bPrev,          1);
        ctlRow->addWidget(m_btnMusicPlay, 2);
        ctlRow->addWidget(bStop,          1);
        ctlRow->addWidget(bNext,          1);

        // Loop + Volume row
        auto *subCtl = new QHBoxLayout();
        subCtl->setSpacing(8);
        auto *bLoop = new QPushButton("循环: 列表");
        bLoop->setCheckable(true);
        bLoop->setStyleSheet(sCtl);
        connect(bLoop, &QPushButton::toggled, this, [this, bLoop, sCtl](bool one) {
            m_musicLoopOne = one;
            bLoop->setText(one ? "循环: 单曲" : "循环: 列表");
            bLoop->setStyleSheet(one
                ? "QPushButton { background:#2D2006; color:#FFD270; border:1px solid #F0A30A; border-radius:9px; padding:10px 6px; font-size:17px; font-weight:bold; }"
                : sCtl);
        });
        auto *bVolDn = new QPushButton("音量 -");
        auto *bVolUp = new QPushButton("音量 +");
        bVolDn->setStyleSheet(sCtl);
        bVolUp->setStyleSheet(sCtl);
        connect(bVolDn, &QPushButton::clicked, this, [this]() {
            if (m_audioRoute == "bt") {
                m_musicSoftVol = qMax(10, m_musicSoftVol - 10);
                mpvIpcQuery(QString(R"({"command":["set_property","volume",%1]})").arg(m_musicSoftVol).toUtf8());
            } else {
                QProcess::startDetached("/usr/local/bin/lumia-vol-step", {"-5"});
            }
        });
        connect(bVolUp, &QPushButton::clicked, this, [this]() {
            if (m_audioRoute == "bt") {
                m_musicSoftVol = qMin(130, m_musicSoftVol + 10);
                mpvIpcQuery(QString(R"({"command":["set_property","volume",%1]})").arg(m_musicSoftVol).toUtf8());
            } else {
                QProcess::startDetached("/usr/local/bin/lumia-vol-step", {"5"});
            }
        });
        subCtl->addWidget(bLoop,  2);
        subCtl->addWidget(bVolDn, 1);
        subCtl->addWidget(bVolUp, 1);

        npvb->addWidget(m_lblTrackTitle);
        npvb->addWidget(m_lblTrackMeta);
        npvb->addWidget(m_sliderMusic);
        npvb->addLayout(ctlRow);
        npvb->addLayout(subCtl);
        vb->addWidget(npCard);

        // Music Library List
        auto *libRow = new QHBoxLayout();
        auto *libHdr = new QLabel("本地曲库 (/srv/media/music/)");
        libHdr->setStyleSheet("font-size: 20px; font-weight: bold; color: #FFFFFF;");
        auto *bRef = new QPushButton("刷新");
        bRef->setFixedWidth(96);
        bRef->setStyleSheet("background:#141822; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:7px 8px; font-size:17px; font-weight:bold;");
        connect(bRef, &QPushButton::clicked, this, &LumiaShell::refreshMusicLibrary);
        libRow->addWidget(libHdr, 1);
        libRow->addWidget(bRef);
        vb->addLayout(libRow);

        m_musicList = new QListWidget();
        m_musicList->setMinimumHeight(250);
        connect(m_musicList, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
            int row = m_musicList->row(item);
            playTrackRow(row);
        });
        vb->addWidget(m_musicList, 1);

        return makeScrollWrap(inner);
    }

    QWidget *buildVideoPage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(16, 10, 16, 14);
        vb->setSpacing(12);

        // Header
        auto *hdrRow = new QHBoxLayout();
        auto *title = new QLabel("AMOLED 视频影院 (mpv)");
        title->setStyleSheet("font-size: 30px; font-weight: bold; color: #00A859;");
        auto *btnBack = new QPushButton("← 主屏");
        btnBack->setFixedWidth(124);
        btnBack->setStyleSheet("background:#11151E; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:8px 10px; font-size:18px; font-weight:bold;");
        connect(btnBack, &QPushButton::clicked, this, [this]() { switchPage(0); });
        hdrRow->addWidget(title, 1);
        hdrRow->addWidget(btnBack);
        vb->addLayout(hdrRow);

        // Route & Engine Banner
        m_lblVideoRoute = new QLabel("渲染: Wayland wlshm 2D (NEON 加速)  |  音频: TFA9887 外放");
        m_lblVideoRoute->setStyleSheet(
            "font-size: 17px; color: #C4F2DA; background:#081610; "
            "padding: 10px 12px; border-radius: 8px; border: 1px solid #1C4A33;");
        m_lblVideoRoute->setWordWrap(true);
        vb->addWidget(m_lblVideoRoute);

        // Orientation selector
        auto *oriRow = new QHBoxLayout();
        oriRow->setSpacing(10);
        auto *bLand = new QPushButton("横屏影院 90° (满屏观影)");
        auto *bPort = new QPushButton("竖屏极速模式 (零旋转最流畅)");
        const QString sOn  = "QPushButton { background:#0B2B1C; color:#8EFFC4; border:2px solid #00A859; border-radius:8px; padding:12px 6px; font-size:18px; font-weight:bold; }";
        const QString sOff = "QPushButton { background:#11151D; color:#9EA8B8; border:1px solid #252E3F; border-radius:8px; padding:12px 6px; font-size:18px; font-weight:bold; }";
        bLand->setStyleSheet(sOn);
        bPort->setStyleSheet(sOff);
        connect(bLand, &QPushButton::clicked, this, [this, bLand, bPort, sOn, sOff]() {
            m_videoLandscape = true;
            bLand->setStyleSheet(sOn);
            bPort->setStyleSheet(sOff);
        });
        connect(bPort, &QPushButton::clicked, this, [this, bLand, bPort, sOn, sOff]() {
            m_videoLandscape = false;
            bLand->setStyleSheet(sOff);
            bPort->setStyleSheet(sOn);
        });
        oriRow->addWidget(bLand, 1);
        oriRow->addWidget(bPort, 1);
        vb->addLayout(oriRow);

        // Library Header
        auto *libRow = new QHBoxLayout();
        auto *libHdr = new QLabel("本地视频库 (/srv/media/videos/)");
        libHdr->setStyleSheet("font-size: 21px; font-weight: bold; color: #FFFFFF;");
        auto *bRef = new QPushButton("刷新列表");
        bRef->setFixedWidth(120);
        bRef->setStyleSheet("background:#141822; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:8px 8px; font-size:17px; font-weight:bold;");
        connect(bRef, &QPushButton::clicked, this, &LumiaShell::refreshVideoLibrary);
        libRow->addWidget(libHdr, 1);
        libRow->addWidget(bRef);
        vb->addLayout(libRow);

        m_videoList = new QListWidget();
        connect(m_videoList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
            playSelectedVideo();
        });
        vb->addWidget(m_videoList, 1);

        // Big Play CTA
        auto *bPlay = new QPushButton("▶  全屏播放选中视频");
        bPlay->setMinimumHeight(68);
        bPlay->setStyleSheet(
            "QPushButton { background:#007D42; color:#FFFFFF; border:2px solid #00D26A; "
            "border-radius:10px; padding:14px; font-size:23px; font-weight:bold; } "
            "QPushButton:pressed { background:#00C864; color:#000000; }");
        connect(bPlay, &QPushButton::clicked, this, &LumiaShell::playSelectedVideo);
        vb->addWidget(bPlay);

        m_lblVideoLog = new QLabel("就绪：将 MP4 / MKV / WEBM 视频放入 /srv/media/videos/ 即可直接播放。");
        m_lblVideoLog->setStyleSheet("font-size: 17px; color: #8EE6A8;");
        m_lblVideoLog->setWordWrap(true);
        vb->addWidget(m_lblVideoLog);

        auto *guide = new QLabel(
            "全屏播放手势：\n"
            "• 轻点屏幕：暂停 / 继续，并弹出进度条\n"
            "• 双击屏幕 或 按左下角电容返回键：立即退出视频回到桌面\n"
            "• 侧边实体音量键：调节音量（支持外放与已连接的蓝牙耳机/音箱）");
        guide->setStyleSheet("font-size: 16px; color: #8FA0B8; background:#0A0D13; padding:12px 14px; border-radius:8px; border:1px solid #1E2534; line-height:140%;");
        guide->setWordWrap(true);
        vb->addWidget(guide);

        return page;
    }

    QWidget *buildGamesPage() {
        auto *page = new QWidget();
        auto *vb = new QVBoxLayout(page);
        vb->setContentsMargins(16, 10, 16, 14);
        vb->setSpacing(11);

        // Header
        auto *hdrRow = new QHBoxLayout();
        auto *title = new QLabel("怀旧游戏厅 (Adreno 225)");
        title->setStyleSheet("font-size: 30px; font-weight: bold; color: #FF2E93;");
        auto *btnBack = new QPushButton("← 主屏");
        btnBack->setFixedWidth(124);
        btnBack->setStyleSheet("background:#11151E; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:8px 10px; font-size:18px; font-weight:bold;");
        connect(btnBack, &QPushButton::clicked, this, [this]() { switchPage(0); });
        hdrRow->addWidget(title, 1);
        hdrRow->addWidget(btnBack);
        vb->addLayout(hdrRow);

        // GPU & Cores Banner
        m_lblGameBanner = new QLabel("GPU 加速: Adreno 225 GLES 2.0 (FD220)  |  音频: TFA9887 外放\n核心: FreeJ2ME-Plus (.jar) · gpSP/mGBA · FCEUmm · Gambatte · bSNES · PSX");
        m_lblGameBanner->setStyleSheet(
            "font-size: 16px; color: #FFD0EA; background:#190812; "
            "padding: 10px 12px; border-radius: 8px; border: 1px solid #5C183E;");
        m_lblGameBanner->setWordWrap(true);
        vb->addWidget(m_lblGameBanner);

        // Hero Native C++/Qt6 Games Row: Bounce Tales HD (2008) + Classic Bounce HD (2001)
        auto *heroRow = new QHBoxLayout();
        heroRow->setSpacing(10);

        auto *bTales = new QPushButton("★ 弹球传说 HD (Bounce Tales)\n原生 C++/GLES2 · 15关4×高清剧情");
        bTales->setMinimumHeight(82);
        bTales->setStyleSheet(
            "QPushButton { background:#2A1505; color:#FFF0D6; border:2px solid #FF9800; "
            "border-radius:10px; padding:8px 8px; font-size:18px; font-weight:bold; } "
            "QPushButton:pressed { background:#FF9800; color:#000000; }");
        connect(bTales, &QPushButton::clicked, this, [this]() {
            stopMusic(false);
            QProcess::startDetached("/usr/local/bin/lumia-bouncetales", {});
            if (m_lblGameLog) m_lblGameLog->setText("正在启动原生 C++/GLES2《弹球传说 HD (Bounce Tales)》（4×超分+宽屏60fps）...");
        });

        auto *bBounce = new QPushButton("● 经典弹球 HD (Bounce)\n原生 C++/GLES2 · 经典10关60fps");
        bBounce->setMinimumHeight(82);
        bBounce->setStyleSheet(
            "QPushButton { background:#2A0810; color:#FFE8EC; border:2px solid #FF3B5C; "
            "border-radius:10px; padding:8px 8px; font-size:18px; font-weight:bold; } "
            "QPushButton:pressed { background:#FF3B5C; color:#000000; }");
        connect(bBounce, &QPushButton::clicked, this, [this]() {
            stopMusic(false);
            QProcess::startDetached("/usr/local/bin/lumia-bounce", {});
            if (m_lblGameLog) m_lblGameLog->setText("正在启动原生 C++/Qt6《诺基亚 Bounce 经典小红球》（横屏 60fps）...");
        });

        heroRow->addWidget(bTales, 1);
        heroRow->addWidget(bBounce, 1);
        vb->addLayout(heroRow);

        // Instant Play Built-in Row
        auto *quickRow = new QHBoxLayout();
        quickRow->setSpacing(10);
        auto makeQuick = [](const QString &txt, const QString &bg, const QString &bd, const QString &fg) {
            auto *b = new QPushButton(txt);
            b->setMinimumHeight(74);
            b->setStyleSheet(QString(
                "QPushButton { background:%1; color:%3; border:2px solid %2; "
                "border-radius:10px; padding:8px 6px; font-size:18px; font-weight:bold; } "
                "QPushButton:pressed { background:%2; color:#000000; }").arg(bg, bd, fg));
            return b;
        };
        auto *bSnake = makeQuick("诺基亚贪吃蛇\n(.JAR J2ME)", "#091E2D", "#00AEEF", "#D6F4FF");
        auto *bBoom  = makeQuick("经典炸弹人\n(Mr.Boom)",     "#230D1B", "#FF2E93", "#FFD6EA");
        auto *b2048  = makeQuick("2048 益智\n(内置核心)",      "#201809", "#F0A30A", "#FFEAB8");
        connect(bSnake, &QPushButton::clicked, this, [this]() {
            launchGamePath("/srv/media/games/j2me/Nokia_Snake_Classic_240x320.jar", "诺基亚贪吃蛇 (.jar)");
        });
        connect(bBoom, &QPushButton::clicked, this, [this]() {
            launchBuiltinGame("mrboom", "经典炸弹人 (Mr.Boom)");
        });
        connect(b2048, &QPushButton::clicked, this, [this]() {
            launchBuiltinGame("2048", "2048 益智");
        });
        quickRow->addWidget(bSnake, 1);
        quickRow->addWidget(bBoom,  1);
        quickRow->addWidget(b2048,  1);
        vb->addLayout(quickRow);

        // Orientation Selector (Portrait AMOLED Handheld/T9 vs Landscape 90°)
        auto *oriRow = new QHBoxLayout();
        oriRow->setSpacing(10);
        auto *bPort = new QPushButton("竖屏专属手柄 / 诺基亚 T9");
        auto *bLand = new QPushButton("横屏全屏 (GBA / FC / SFC)");
        const QString gOn  = "QPushButton { background:#2A0B1D; color:#FF8AC4; border:2px solid #FF2E93; border-radius:8px; padding:11px 6px; font-size:17px; font-weight:bold; }";
        const QString gOff = "QPushButton { background:#11151D; color:#9EA8B8; border:1px solid #252E3F; border-radius:8px; padding:11px 6px; font-size:17px; font-weight:bold; }";
        bPort->setStyleSheet(gOn);
        bLand->setStyleSheet(gOff);
        connect(bPort, &QPushButton::clicked, this, [this, bPort, bLand, gOn, gOff]() {
            m_gameLandscape = false;
            bPort->setStyleSheet(gOn);
            bLand->setStyleSheet(gOff);
        });
        connect(bLand, &QPushButton::clicked, this, [this, bPort, bLand, gOn, gOff]() {
            m_gameLandscape = true;
            bPort->setStyleSheet(gOff);
            bLand->setStyleSheet(gOn);
        });
        oriRow->addWidget(bPort, 1);
        oriRow->addWidget(bLand, 1);
        vb->addLayout(oriRow);

        // ROM Library Header
        auto *libRow = new QHBoxLayout();
        auto *libHdr = new QLabel("本地游戏库 (/srv/media/games/)");
        libHdr->setStyleSheet("font-size: 20px; font-weight: bold; color: #FFFFFF;");
        auto *bRef = new QPushButton("刷新列表");
        bRef->setFixedWidth(120);
        bRef->setStyleSheet("background:#141822; color:#C4CCD8; border:1px solid #2A3242; border-radius:8px; padding:8px 8px; font-size:17px; font-weight:bold;");
        connect(bRef, &QPushButton::clicked, this, &LumiaShell::refreshGameLibrary);
        libRow->addWidget(libHdr, 1);
        libRow->addWidget(bRef);
        vb->addLayout(libRow);

        m_gameList = new QListWidget();
        connect(m_gameList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
            playSelectedGame();
        });
        vb->addWidget(m_gameList, 1);

        // Action Row: Primary Launch CTA + RetroArch Ozone Menu
        auto *actRow = new QHBoxLayout();
        actRow->setSpacing(10);
        auto *bPlay = new QPushButton("▶  启动选中游戏");
        bPlay->setMinimumHeight(66);
        bPlay->setStyleSheet(
            "QPushButton { background:#A30056; color:#FFFFFF; border:2px solid #FF2E93; "
            "border-radius:10px; padding:12px; font-size:22px; font-weight:bold; } "
            "QPushButton:pressed { background:#FF2E93; color:#000000; }");
        connect(bPlay, &QPushButton::clicked, this, &LumiaShell::playSelectedGame);

        auto *bMenu = new QPushButton("RetroArch\n高级菜单");
        bMenu->setMinimumHeight(66);
        bMenu->setFixedWidth(168);
        bMenu->setStyleSheet(
            "QPushButton { background:#111622; color:#C8D4E6; border:1px solid #2E3A50; "
            "border-radius:10px; padding:6px; font-size:16px; font-weight:bold; } "
            "QPushButton:pressed { background:#00AEEF; color:#000000; }");
        connect(bMenu, &QPushButton::clicked, this, [this]() {
            stopMusic(false);
            QProcess::startDetached("/usr/local/bin/lumia-game-play", {"--menu"});
            if (m_lblGameLog) m_lblGameLog->setText("正在启动 RetroArch Ozone 高级菜单...");
        });
        actRow->addWidget(bPlay, 1);
        actRow->addWidget(bMenu);
        vb->addLayout(actRow);

        m_lblGameLog = new QLabel("就绪：支持直拷 .jar / .gba / .nes / .gbc / .sfc / .chd 到 /srv/media/games/ 子目录。");
        m_lblGameLog->setStyleSheet("font-size: 16px; color: #FF9AD0;");
        m_lblGameLog->setWordWrap(true);
        vb->addWidget(m_lblGameLog);

        auto *guide = new QLabel(
            "触控手柄说明（纯黑 AMOLED 防烧屏 · 画面零遮挡）：\n"
            "• 底部红键 EXIT：立即退出游戏回到桌面  |  MENU：唤出 RetroArch 菜单  |  SAVE/LOAD：即时存档读档\n"
            "• 诺基亚 J2ME (.jar)：自动切换经典 T9 九宫格 (1-9, *, 0, #, 左右软键, 方向键与 OK)");
        guide->setStyleSheet("font-size: 15px; color: #8FA0B8; background:#0A0D13; padding:11px 13px; border-radius:8px; border:1px solid #1E2534; line-height:140%;");
        guide->setWordWrap(true);
        vb->addWidget(guide);

        return page;
    }

    QWidget *buildDockBar() {
        auto *bar = new QWidget();
        bar->setFixedHeight(84);
        bar->setStyleSheet("background-color: #000000; border-top: 1px solid #1C202A;");
        auto *hb = new QHBoxLayout(bar);
        hb->setContentsMargins(10, 10, 10, 10);
        hb->setSpacing(10);

        auto addDock = [&](const QString &lbl, auto fn, bool trackPage) {
            auto *b = new QPushButton(lbl);
            b->setMinimumHeight(60);
            b->setStyleSheet("background:#08090C; color:#9BA4B4; border:1px solid #1C202B; border-radius:8px; font-size:19px; font-weight:bold; padding:10px 4px;");
            connect(b, &QPushButton::clicked, this, fn);
            hb->addWidget(b, 1);
            if (trackPage) m_dockBtns.append(b);
            return b;
        };

        addDock("桌面", [this]() { switchPage(0); }, true);
        addDock("设置", [this]() { switchPage(1); }, true);
        addDock("监控", [this]() { switchPage(2); }, true);
        addDock("键盘", []() { QProcess::startDetached("/usr/local/bin/lumia-osk-toggle", {}); }, false);
        auto *bOff = addDock("熄屏", []() { QProcess::startDetached("/usr/local/bin/lumia-screen-toggle", {}); }, false);
        bOff->setStyleSheet("background:#140B0C; color:#F0A30A; border:1px solid #4A3210; border-radius:8px; font-size:19px; font-weight:bold; padding:10px 4px;");

        // Highlight Home initially
        m_dockBtns[0]->setStyleSheet("background:#0E1B2B; color:#00AEEF; border:1px solid #00AEEF; border-radius:8px; font-size:19px; font-weight:bold; padding:10px 4px;");
        return bar;
    }

    QString m_backlightPath;
    StatusBar *m_statusBar = nullptr;
    QStackedWidget *m_stack = nullptr;
    QVector<QPushButton *> m_dockBtns;
    MetroTile *m_tileCam = nullptr;
    MetroTile *m_tileUsb = nullptr;
    MetroTile *m_tileMusic = nullptr;
    MetroTile *m_tileHw = nullptr;

    QLabel *m_lblBri = nullptr;
    QLabel *m_lblVol = nullptr;
    QPushButton *m_btnTorch = nullptr;
    QLabel *m_lblWifiStatus = nullptr;
    QListWidget *m_wifiList = nullptr;
    QLineEdit *m_wifiPass = nullptr;

    QLabel *m_lblSysInfo = nullptr;
    QLabel *m_lblBatDetail = nullptr;
    QVector<QProgressBar *> m_thermalBars;
    QProgressBar *m_barRam = nullptr;
    QProgressBar *m_barXfs = nullptr;

    QString m_hubMode;
    QLabel *m_hubTitle = nullptr;
    QLabel *m_hubDesc = nullptr;
    QPushButton *m_hubAction1 = nullptr;
    QPushButton *m_hubAction2 = nullptr;
    QLabel *m_hubStatus = nullptr;

    // USB ConfigFS Rescue Toolbox state & widgets
    QString m_curUsbMode = "dev";
    QString m_curUsbImg;
    bool m_usbBusy = false;
    int m_padSensIdx = 1;
    QLabel *m_lblUsbBanner = nullptr;
    QLabel *m_lblIsoSpace = nullptr;
    QLabel *m_lblUsbLog = nullptr;
    QLabel *m_lblHidHint = nullptr;
    QStackedWidget *m_usbSubStack = nullptr;
    QVector<QPushButton *> m_usbTabBtns;
    QListWidget *m_isoList = nullptr;
    QPushButton *m_btnIsoRo = nullptr;
    QPushButton *m_btnModeDevHid = nullptr;
    QPushButton *m_btnModeDev = nullptr;
    QPushButton *m_btnModeHid = nullptr;
    QPushButton *m_btnModeRndis = nullptr;
    QWidget *m_hidKbdPanel = nullptr;
    QPushButton *m_btnPadFull = nullptr;
    QLineEdit *m_hidTextEdit = nullptr;
    HidTouchpad *m_touchpad = nullptr;

    // Stage 3A+3B Music, Bluetooth A2DP & Video state & widgets
    QString m_audioRoute = "speaker";
    QString m_btConnMac, m_btConnName;
    bool m_btBusy = false;
    QLabel *m_lblAudioBanner = nullptr;
    QPushButton *m_btnOutSpeaker = nullptr;
    QPushButton *m_btnOutBt = nullptr;
    QWidget *m_btPanel = nullptr;
    QListWidget *m_btList = nullptr;
    QLabel *m_lblBtLog = nullptr;
    QLabel *m_lblTrackTitle = nullptr;
    QLabel *m_lblTrackMeta = nullptr;
    QSlider *m_sliderMusic = nullptr;
    QPushButton *m_btnMusicPlay = nullptr;
    QListWidget *m_musicList = nullptr;
    QProcess *m_musicProc = nullptr;
    QTimer *m_musicTimer = nullptr;
    int m_curTrackRow = -1;
    QString m_curTrackName, m_curTrackExt;
    double m_musicDur = 0.0;
    int m_musicSoftVol = 100;
    bool m_musicPaused = false;
    bool m_musicLoopOne = false;
    bool m_musicManualStop = false;

    bool m_videoLandscape = true;
    QLabel *m_lblVideoRoute = nullptr;
    QListWidget *m_videoList = nullptr;
    QLabel *m_lblVideoLog = nullptr;

    // Stage 3C Retro Gaming Hub state & widgets
    bool m_gameLandscape = false;
    QLabel *m_lblGameBanner = nullptr;
    QListWidget *m_gameList = nullptr;
    QLabel *m_lblGameLog = nullptr;

    QTimer *m_timer = nullptr;
};

int main(int argc, char **argv) {
    qputenv("QT_QPA_PLATFORM", "wayland");
    QApplication app(argc, argv);
    app.setApplicationName("lumia-shell");
    QGuiApplication::setDesktopFileName("lumia-shell");

    int initPage = 0;
    int initUsbTab = 0;
    bool padFs = false;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == "--page" && i + 1 < args.size()) initPage = args[++i].toInt();
        else if (args[i] == "--usb-tab" && i + 1 < args.size()) initUsbTab = args[++i].toInt();
        else if (args[i] == "--pad-fs") padFs = true;
    }

    LumiaShell win;
    win.show();
    if (initPage != 0 || initUsbTab != 0 || padFs)
        win.openInitialPage(initPage, initUsbTab, padFs);
    return app.exec();
}

#include "main.moc"
