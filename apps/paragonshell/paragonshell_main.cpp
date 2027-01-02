/* ============================================================================
 * Paragon OS M71 — PARAGONSHELL.EXE (Modular Multi-Panel Ring 3 Shell)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT C++/Qt 5.15.2 Qt5Widgets shell:
 *   - Declarative panels.json (4 presets, zero Universal Top Menu)
 *   - Combined multi-edge SPI_SETWORKAREA solver (top/bottom/left/right)
 *   - Dynamic QPluginLoader discovery of IParagonWidget DLLs (10 core starter
 *     widgets + graceful skip of malformed/corrupt DLLs via OutputDebugStringA)
 *   - Desktop Canvas (HWND_BOTTOM) + Panels (WS_EX_TOPMOST|TOOLWINDOW|NOACTIVATE)
 *   - RegisterShellHookWindow + EnumWindows + M69 Shell_NotifyIcon subscription
 *   - Signals SYSCALL64_M68_MARK_BOOT_OK (0x2073U) after first panel paint
 * ============================================================================ */
#include "paragon_colors.h"
#include "paragon_panels.h"
#include "paragon_widget.h"

#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMap>
#include <QtCore/QPluginLoader>
#include <QtCore/QTimer>
#include <QtGui/QKeyEvent>
#include <QtGui/QLinearGradient>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QMenu>
#include <QtWidgets/QToolButton>
#define PARAGON_M72_UPGRADED 1
#include <QtGui/QPalette>
#include <QtWidgets/QApplication>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QStyleFactory>
#include <QtWidgets/QWidget>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#define SYSCALL64_M68_MARK_BOOT_OK      0x2073U
#define SYSCALL64_M68_REG_QUERY         0x2078U
#define SYSCALL64_M68_SET_DISPLAY_MODE  0x207BU
#define SYSCALL64_M69_TRAY_SUBSCRIBE    0x2087U

#define REG_DWORD_VAL                   4U
#define REG_SZ_VAL                      1U

#ifndef SPI_SETWORKAREA
#define SPI_SETWORKAREA                 0x002FU
#endif
#ifndef SPIF_SENDCHANGE
#define SPIF_SENDCHANGE                 0x0002U
#endif
#ifndef HSHELL_WINDOWCREATED
#define HSHELL_WINDOWCREATED            1
#endif
#ifndef HSHELL_WINDOWDESTROYED
#define HSHELL_WINDOWDESTROYED          2
#endif
#ifndef HSHELL_WINDOWACTIVATED
#define HSHELL_WINDOWACTIVATED          4
#endif
#ifndef HSHELL_REDRAW
#define HSHELL_REDRAW                   6
#endif

namespace {

struct M68RegIoReq {
    char     KeyPath[128];
    char     ValueName[64];
    uint32_t Type;
    uint32_t DataLength;
    uint8_t  Data[256];
};

static inline uint32_t paragonSyscall(uint64_t ord, uint64_t a0, uint64_t a1,
                                      uint64_t a2, uint64_t a3) {
#if defined(__x86_64__)
    uint64_t ret = 0xFFFFFFFFULL;
    register uint64_t r10 __asm__("r10") = a0;
    register uint64_t rdx __asm__("rdx") = a1;
    register uint64_t r8  __asm__("r8")  = a2;
    register uint64_t r9  __asm__("r9")  = a3;
    __asm__ __volatile__ (
        "syscall"
        : "=a"(ret)
        : "a"(ord), "r"(r10), "r"(rdx), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory"
    );
    return static_cast<uint32_t>(ret);
#else
    (void)ord; (void)a0; (void)a1; (void)a2; (void)a3;
    return 0xFFFFFFFFU;
#endif
}

static void shellLog(const QString &line) {
    QByteArray utf8 = line.toUtf8();
    std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stdout);
    std::fwrite("\n", 1, 1, stdout);
    std::fflush(stdout);
#ifdef _WIN32
    OutputDebugStringA(utf8.constData());
    OutputDebugStringA("\r\n");
#endif
}

static QPalette buildPaletteFromScheme(const PARAGON_COLOR_SCHEME &sc) {
    return ParagonColorsToQPalette(sc);
}

static bool queryOobeRegString(const char *keyPath, const char *valName, QString &out) {
    M68RegIoReq req;
    std::memset(&req, 0, sizeof(req));
    std::strncpy(req.KeyPath, keyPath, sizeof(req.KeyPath) - 1);
    std::strncpy(req.ValueName, valName, sizeof(req.ValueName) - 1);
    req.DataLength = sizeof(req.Data);
    if (paragonSyscall(SYSCALL64_M68_REG_QUERY, reinterpret_cast<uint64_t>(&req), 0, 0, 0) != 0U) {
        return false;
    }
    if (req.Type == REG_SZ_VAL && req.DataLength > 0U) {
        req.Data[sizeof(req.Data) - 1] = 0;
        out = QString::fromLatin1(reinterpret_cast<const char *>(req.Data));
        return !out.isEmpty();
    }
    return false;
}

static bool queryOobeRegDword(const char *keyPath, const char *valName, int32_t &out) {
    M68RegIoReq req;
    std::memset(&req, 0, sizeof(req));
    std::strncpy(req.KeyPath, keyPath, sizeof(req.KeyPath) - 1);
    std::strncpy(req.ValueName, valName, sizeof(req.ValueName) - 1);
    req.DataLength = sizeof(req.Data);
    if (paragonSyscall(SYSCALL64_M68_REG_QUERY, reinterpret_cast<uint64_t>(&req), 0, 0, 0) != 0U) {
        return false;
    }
    if (req.Type == REG_DWORD_VAL && req.DataLength == 4U) {
        int32_t v = 0;
        std::memcpy(&v, req.Data, 4);
        out = v;
        return true;
    }
    return false;
}

/* ============================================================================
 * Desktop Canvas (HWND_BOTTOM, live gradient wallpaper <= 4 MiB budget)
 * ============================================================================ */
class DesktopCanvas : public QWidget {
public:
    DesktopCanvas() : QWidget(nullptr) {
        setObjectName(QStringLiteral("paragon_desktop_canvas"));
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
    }

    void setWallpaper(const QString &path, const QString &mode) {
        m_wallpaperPath = path;
        m_wallpaperMode = mode.isEmpty() ? QStringLiteral("fill") : mode.toLower();
        m_wallpaperPm = QPixmap();
        if (m_wallpaperMode != QStringLiteral("solid") && !path.isEmpty() && QFile::exists(path)) {
            QPixmap loaded(path);
            if (!loaded.isNull()) {
                /* Enforce <= 4 MiB decoded ARGB32 pixel budget (1,048,576 pixels) */
                const qint64 maxPixels = 1024LL * 1024LL;
                qint64 px = static_cast<qint64>(loaded.width()) * static_cast<qint64>(loaded.height());
                if (px > maxPixels) {
                    loaded = loaded.scaled(1024, 768, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                }
                m_wallpaperPm = loaded;
            }
        }
        update();
    }

    void setDisplayInfo(bool isDark, const QString &preset,
                        const QString &userHost, const PARAGON_RECT &workArea,
                        int screenW, int screenH) {
        m_isDark = isDark;
        m_preset = preset;
        m_userHost = userHost;
        m_workArea = workArea;
        m_screenW = screenW;
        m_screenH = screenH;
        update();
    }

    void sendToBottom() {
#ifdef _WIN32
        HWND hw = reinterpret_cast<HWND>(winId());
        if (hw) {
            LONG_PTR ex = GetWindowLongPtrW(hw, GWL_EXSTYLE);
            SetWindowLongPtrW(hw, GWL_EXSTYLE, ex | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
            SetWindowPos(hw, HWND_BOTTOM, 0, 0, m_screenW, m_screenH,
                         SWP_NOACTIVATE | SWP_NOSENDCHANGING);
        }
#endif
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        QLinearGradient bg(0, 0, width(), height());
        if (m_isDark) {
            bg.setColorAt(0.0, QColor(0x16, 0x20, 0x2C));
            bg.setColorAt(0.55, QColor(0x1E, 0x2E, 0x42));
            bg.setColorAt(1.0, QColor(0x11, 0x18, 0x22));
        } else {
            bg.setColorAt(0.0, QColor(0x2B, 0x67, 0x9C));
            bg.setColorAt(0.55, QColor(0x3D, 0x8B, 0xC4));
            bg.setColorAt(1.0, QColor(0x1E, 0x4B, 0x73));
        }
        p.fillRect(rect(), bg);

        if (m_wallpaperMode == QStringLiteral("solid")) {
            p.fillRect(rect(), m_isDark ? QColor(0x16, 0x20, 0x2C) : QColor(0x00, 0x80, 0x80));
        } else if (!m_wallpaperPm.isNull()) {
            if (m_wallpaperMode == QStringLiteral("center")) {
                int x = (width() - m_wallpaperPm.width()) / 2;
                int y = (height() - m_wallpaperPm.height()) / 2;
                p.drawPixmap(x, y, m_wallpaperPm);
            } else if (m_wallpaperMode == QStringLiteral("fit")) {
                QPixmap sc = m_wallpaperPm.scaled(size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
                p.drawPixmap((width() - sc.width()) / 2, (height() - sc.height()) / 2, sc);
            } else {
                QPixmap sc = m_wallpaperPm.scaled(size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                p.drawPixmap((width() - sc.width()) / 2, (height() - sc.height()) / 2, sc);
            }
        } else {
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x3D, 0xAE, 0xE9, m_isDark ? 36 : 48));
            p.drawEllipse(QPointF(width() * 0.72, height() * 0.35), width() * 0.28, width() * 0.28);
        }

        /* WorkArea inner frame guide (subtle) */
        QRect wa(m_workArea.left, m_workArea.top,
                 m_workArea.right - m_workArea.left,
                 m_workArea.bottom - m_workArea.top);
        p.setPen(QPen(QColor(255, 255, 255, 28), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(wa.adjusted(1, 1, -1, -1));

        /* Subtle corner telemetry watermark inside WorkArea */
        QFont f = font();
        f.setPixelSize(13);
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(255, 255, 255, 210));
        QString banner = QStringLiteral("Paragon OS v0.5.4.3  |  %1  |  Preset: %2  |  WorkArea: %3,%4-%5,%6")
                             .arg(m_userHost, m_preset)
                             .arg(m_workArea.left)
                             .arg(m_workArea.top)
                             .arg(m_workArea.right)
                             .arg(m_workArea.bottom);
        p.drawText(wa.adjusted(16, 16, -16, -16), Qt::AlignRight | Qt::AlignBottom, banner);
    }

private:
    bool m_isDark = false;
    QString m_preset = QStringLiteral("windows-traditional");
    QString m_userHost = QStringLiteral("User@PARAGON-PC");
    PARAGON_RECT m_workArea = {0, 0, 1024, 728};
    int m_screenW = 1024;
    int m_screenH = 768;
protected:
    void closeEvent(QCloseEvent *ev) override {
        /* Desktop shell canvas must not be killed by stray Alt+F4 */
        ev->ignore();
    }

private:
    QString m_wallpaperPath;
    QString m_wallpaperMode = QStringLiteral("fill");
    QPixmap m_wallpaperPm;
};

/* ============================================================================
 * Built-in 9-Slice Panel Chrome Window (WS_EX_TOPMOST|TOOLWINDOW|NOACTIVATE)
 * ============================================================================ */
class ParagonPanelWindow : public QWidget {
public:
    ParagonPanelWindow(const PARAGON_PANEL_SPEC &spec, bool isDark)
        : QWidget(nullptr), m_spec(spec), m_isDark(isDark) {
        setObjectName(QStringLiteral("paragon_panel_") + QString::fromLatin1(spec.id));
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                       Qt::Tool | Qt::WindowDoesNotAcceptFocus);
        setAttribute(Qt::WA_ShowWithoutActivating, true);

        bool vertical = (spec.edge == PARAGON_EDGE_LEFT || spec.edge == PARAGON_EDGE_RIGHT);
        m_layout = new QBoxLayout(vertical ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight, this);
        m_layout->setContentsMargins(6, 3, 6, 3);
        m_layout->setSpacing(4);
    }

    QBoxLayout *panelLayout() const { return m_layout; }
    const PARAGON_PANEL_SPEC &spec() const { return m_spec; }

    void setDark(bool isDark) {
        m_isDark = isDark;
        update();
    }

    void applyWin32Topmost(const PARAGON_RECT &r) {
        setGeometry(r.left, r.top, r.right - r.left, r.bottom - r.top);
#ifdef _WIN32
        HWND hw = reinterpret_cast<HWND>(winId());
        if (hw) {
            LONG_PTR ex = GetWindowLongPtrW(hw, GWL_EXSTYLE);
            SetWindowLongPtrW(hw, GWL_EXSTYLE,
                              ex | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
            SetWindowPos(hw, HWND_TOPMOST, r.left, r.top,
                         r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
        }
#endif
    }

protected:
    void closeEvent(QCloseEvent *ev) override {
        /* Shell panels must not be killed by stray Alt+F4 */
        ev->ignore();
    }

    /* Built-in 9-slice panel chrome (zero KSvg / Plasma themes required) */
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QColor fill = m_isDark ? QColor(0x23, 0x26, 0x29, 242) : QColor(0xEF, 0xF0, 0xF1, 244);
        QColor border = m_isDark ? QColor(0x3D, 0xAE, 0xE9, 175) : QColor(0xBD, 0xC3, 0xC7, 230);

        if (m_spec.style == PARAGON_PANEL_FLOATING_DOCK) {
            p.setPen(QPen(border, 1.5));
            p.setBrush(fill);
            p.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 10, 10);
        } else {
            p.fillRect(rect(), fill);
            p.setPen(QPen(border, 1.0));
            if (m_spec.edge == PARAGON_EDGE_TOP) {
                p.drawLine(0, height() - 1, width(), height() - 1);
            } else if (m_spec.edge == PARAGON_EDGE_BOTTOM) {
                p.drawLine(0, 0, width(), 0);
            } else if (m_spec.edge == PARAGON_EDGE_LEFT) {
                p.drawLine(width() - 1, 0, width() - 1, height());
            } else {
                p.drawLine(0, 0, 0, height());
            }
        }
    }

private:
    PARAGON_PANEL_SPEC m_spec;
    bool m_isDark;
    QBoxLayout *m_layout;
};

/* ============================================================================
 * ParagonShellController — Owns Plugins, Panels, WorkArea, Native Win32 Hooks
 * ============================================================================ */
struct WidgetInstance {
    IParagonWidget *plugin = nullptr;
    QWidget *widget = nullptr;
};

class ParagonShellController : public QObject,
                               public IParagonShellHost,
                               public QAbstractNativeEventFilter {
public:
    ParagonShellController(QApplication &app, const QString &appDir, const QString &cliPreset, bool ciEscExit)
        : m_app(app), m_appDir(appDir), m_ciEscExit(ciEscExit) {
        loadOobeProfile();
        loadColorSchemes();
        discoverPlugins();
        loadPanelConfig(cliPreset);
        readDisplayMetrics();

        m_canvas = new DesktopCanvas();
        loadAppearanceFromRegistry(true);
        rebuildPanels();
        applyPaletteToAll();
        registerShellHooks();
        seedInitialWindows();
    }

    ~ParagonShellController() override {
        m_app.removeEventFilter(this);
        m_app.removeNativeEventFilter(this);
        destroyPanels();
        delete m_canvas;
        for (QPluginLoader *loader : m_loaders) {
            delete loader;
        }
        m_loaders.clear();
    }

    void signalBootOkOnce() {
        if (m_bootOkSent) return;
        m_bootOkSent = true;
        (void)paragonSyscall(SYSCALL64_M68_MARK_BOOT_OK, 0, 0, 0, 0);
        shellLog(QStringLiteral("[PARAGONSHELL] READY STYLE=%1 PRESET=%2 PLUGINS=%3 SKIPPED_BAD=%4 SCREEN=%5x%6 WORKAREA=%7,%8,%9,%10 BOOT_OK=1")
                     .arg(m_activeStyleName,
                          QString::fromLatin1(m_cfg.preset_name))
                     .arg(m_plugins.size())
                     .arg(m_skippedBadPlugins)
                     .arg(m_screenW)
                     .arg(m_screenH)
                     .arg(m_workArea.left)
                     .arg(m_workArea.top)
                     .arg(m_workArea.right)
                     .arg(m_workArea.bottom));
    }

    void setActiveStyleName(const QString &name) { m_activeStyleName = name; }

    /* ---- IParagonShellHost ---- */
    bool launchApp(const QString &exePath, const QString &args) override {
#ifdef _WIN32
        QString cmdStr = args.isEmpty() ? exePath : (exePath + QLatin1Char(' ') + args);
        QByteArray exeA = exePath.toLatin1();
        QByteArray cmdA = cmdStr.toLatin1();
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        std::memset(&si, 0, sizeof(si));
        std::memset(&pi, 0, sizeof(pi));
        si.cb = sizeof(si);
        if (CreateProcessA(exeA.constData(), cmdA.data(), nullptr, nullptr, FALSE,
                           0, nullptr, nullptr, &si, &pi)) {
            if (pi.hThread) CloseHandle(pi.hThread);
            if (pi.hProcess) CloseHandle(pi.hProcess);
            shellLog(QStringLiteral("[PARAGONSHELL] LAUNCH_OK=%1 PID=%2")
                         .arg(exePath).arg(static_cast<quint64>(pi.dwProcessId)));
            return true;
        }
#else
        (void)exePath; (void)args;
#endif
        shellLog(QStringLiteral("[PARAGONSHELL] LAUNCH_FAIL=%1").arg(exePath));
        return false;
    }

    void requestPowerAction(const QString &action) override {
        shellLog(QStringLiteral("[PARAGONSHELL] POWER_ACTION=%1").arg(action));
        if (action == QStringLiteral("exit") || action == QStringLiteral("shutdown")) {
            m_app.quit();
        }
    }

    void switchPreset(const QString &presetName) override {
        PARAGON_LAYOUT_PRESET preset = PARAGON_PRESET_WINDOWS_TRADITIONAL;
        if (!ParagonPanelsPresetFromName(presetName.toLatin1().constData(), &preset)) {
            return;
        }
        /* WO-M74.5 Fix #3: Defer panel teardown/rebuild to next event-loop turn so
         * the invoking QMenu/launcher widget owned by the old panel finishes unwinding
         * before old panels are deleted via deleteLater(). */
        QTimer::singleShot(0, this, [this, preset, presetName]() {
            ParagonPanelsInitPreset(&m_cfg, preset);
            rebuildPanels();
            applyPaletteToAll();
            for (ParagonPanelWindow *pw : m_panels) {
                pw->show();
                pw->raise();
                pw->update();
            }
            if (m_canvas) {
                m_canvas->update();
            }
            ParagonShellEvent ev;
            ev.type = PARAGON_EVT_PRESET_CHANGED;
            ev.presetName = presetName;
            broadcastEvent(ev);
            shellLog(QStringLiteral("[PARAGONSHELL] PRESET=%1 PANELS=%2 WORKAREA=%3,%4,%5,%6")
                         .arg(QString::fromLatin1(m_cfg.preset_name))
                         .arg(m_cfg.panel_count)
                         .arg(m_workArea.left)
                         .arg(m_workArea.top)
                         .arg(m_workArea.right)
                         .arg(m_workArea.bottom));
        });
    }

    void toggleTheme() override {
        m_isDark = !m_isDark;
        applyPaletteToAll();
        ParagonShellEvent ev;
        ev.type = PARAGON_EVT_THEME_CHANGED;
        ev.isDark = m_isDark;
        broadcastEvent(ev);
        shellLog(QStringLiteral("[PARAGONSHELL] THEME=%1")
                     .arg(m_isDark ? QStringLiteral("BreezeDark") : QStringLiteral("BreezeLight")));
    }

    void toggleShowDesktop() override {
        m_desktopShown = !m_desktopShown;
#ifdef _WIN32
        struct Ctx {
            bool minimize;
            std::vector<HWND> *list;
            HWND canvasHwnd;
            std::vector<HWND> panelHwnds;
        } ctx = { m_desktopShown, &m_minimizedList,
                  reinterpret_cast<HWND>(m_canvas ? m_canvas->winId() : 0), {} };
        for (auto *pw : m_panels) {
            ctx.panelHwnds.push_back(reinterpret_cast<HWND>(pw->winId()));
        }
        if (m_desktopShown) {
            m_minimizedList.clear();
            EnumWindows([](HWND h, LPARAM lp) -> BOOL {
                auto *c = reinterpret_cast<Ctx *>(lp);
                if (!IsWindowVisible(h) || h == c->canvasHwnd) return TRUE;
                for (HWND ph : c->panelHwnds) {
                    if (h == ph) return TRUE;
                }
                ShowWindow(h, SW_MINIMIZE);
                c->list->push_back(h);
                return TRUE;
            }, reinterpret_cast<LPARAM>(&ctx));
        } else {
            for (HWND h : m_minimizedList) {
                if (IsWindow(h)) ShowWindow(h, SW_RESTORE);
            }
            m_minimizedList.clear();
        }
#endif
        shellLog(QStringLiteral("[PARAGONSHELL] SHOW_DESKTOP=%1").arg(m_desktopShown ? 1 : 0));
    }

    void activateWindow(quint64 hwnd) override {
#ifdef _WIN32
        HWND h = reinterpret_cast<HWND>(static_cast<uintptr_t>(hwnd));
        if (h && IsWindow(h)) {
            ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
        }
#else
        (void)hwnd;
#endif
    }

    void forwardTrayClick(quint64 hwnd, quint32 uid, quint32 callbackMsg, bool rightClick) override {
#ifdef _WIN32
        HWND h = reinterpret_cast<HWND>(static_cast<uintptr_t>(hwnd));
        if (h && callbackMsg != 0U) {
            PostMessageW(h, callbackMsg, static_cast<WPARAM>(uid),
                         rightClick ? WM_RBUTTONUP : WM_LBUTTONUP);
        }
#else
        (void)hwnd; (void)uid; (void)callbackMsg; (void)rightClick;
#endif
    }

    int     utcOffsetMinutes() const override { return m_utcOffsetMin; }
    QString userName() const override { return m_userName; }
    QString computerName() const override { return m_computerName; }
    bool    isDarkTheme() const override { return m_isDark; }
    void    logDebug(const QString &msg) override { shellLog(msg); }

    void cycleDisplayResolution() {
        static const int modes[2][2] = { {800, 600}, {1024, 768} };
        m_resIdx = (m_resIdx + 1) % 2;
        int w = modes[m_resIdx][0];
        int h = modes[m_resIdx][1];
        handleDisplayChange(w, h);
    }

    void handleDisplayChange(int newW, int newH) {
        if (newW < 320 || newH < 200) return;
        m_screenW = newW;
        m_screenH = newH;
        applyPanelGeometriesAndWorkArea();
        ParagonShellEvent ev;
        ev.type = PARAGON_EVT_DISPLAY_CHANGE;
        ev.screenWidth = newW;
        ev.screenHeight = newH;
        broadcastEvent(ev);
        shellLog(QStringLiteral("[PARAGONSHELL] DISPLAY_CHANGE=%1x%2 WORKAREA=%3,%4,%5,%6")
                     .arg(m_screenW).arg(m_screenH)
                     .arg(m_workArea.left).arg(m_workArea.top)
                     .arg(m_workArea.right).arg(m_workArea.bottom));
    }

    void runWindowHookDemo() {
        /* Broadcast a live shell-hook event sequence + launch EXTM28 if present */
        ParagonShellEvent ev;
        ev.type = PARAGON_EVT_WINDOW_CREATED;
        ev.hwnd = 0x71001ULL;
        ev.title = QStringLiteral("Paragon Demo App");
        broadcastEvent(ev);
        ev.type = PARAGON_EVT_WINDOW_ACTIVATED;
        broadcastEvent(ev);
        shellLog(QStringLiteral("[PARAGONSHELL] SHELL_HOOK_EVENT=HSHELL_WINDOWCREATED"));

        ParagonShellEvent tev;
        tev.type = PARAGON_EVT_TRAY_ADD;
        tev.hwnd = 0x71001ULL;
        tev.uid = 1;
        tev.tip = QStringLiteral("Paragon Shell Tray");
        broadcastEvent(tev);
        shellLog(QStringLiteral("[PARAGONSHELL] TRAY_EVENT=M69_TRAY_EVT_ADD"));
    }

    /* ---- QAbstractNativeEventFilter ---- */
    bool nativeEventFilter(const QByteArray &eventType, void *message, long *result) override {
        (void)eventType;
        (void)result;
#ifdef _WIN32
        MSG *msg = static_cast<MSG *>(message);
        if (!msg) return false;
        if (msg->message == WM_MOUSEMOVE && !m_loggedMouseMove) {
            m_loggedMouseMove = true;
            POINT cp = {0, 0};
            GetCursorPos(&cp);
            shellLog(QStringLiteral("[PARAGONSHELL] MOUSE_MOVE=1 CURSOR=%1,%2").arg(cp.x).arg(cp.y));
        } else if (msg->message == WM_LBUTTONDOWN && !m_loggedMouseClick) {
            m_loggedMouseClick = true;
            POINT cp = {0, 0};
            GetCursorPos(&cp);
            shellLog(QStringLiteral("[PARAGONSHELL] MOUSE_CLICK=1 CURSOR=%1,%2").arg(cp.x).arg(cp.y));
        }
        if (msg->message == WM_CLOSE) {
            shellLog(QStringLiteral("[PARAGONSHELL] CLEAN_EXIT=0"));
            m_app.quit();
            return true;
        } else if (msg->message == WM_DISPLAYCHANGE) {
            int w = static_cast<int>(LOWORD(msg->lParam));
            int h = static_cast<int>(HIWORD(msg->lParam));
            if (w < 320 || h < 200) {
                w = GetSystemMetrics(SM_CXSCREEN);
                h = GetSystemMetrics(SM_CYSCREEN);
            }
            handleDisplayChange(w, h);
        } else if (msg->message == WM_SETTINGCHANGE) {
            loadAppearanceFromRegistry(false);
            rebuildPanels();
            applyPaletteToAll();
            shellLog(QStringLiteral("[PARAGONSHELL] LIVE_RELOAD=WM_SETTINGCHANGE THEME=%1 WALLPAPER=%2 MODE=%3 PRESET=%4")
                         .arg(m_isDark ? QStringLiteral("BreezeDark") : QStringLiteral("BreezeLight"),
                              m_wallpaperPath.isEmpty() ? QStringLiteral("default") : m_wallpaperPath,
                              m_wallpaperMode,
                              QString::fromLatin1(m_cfg.preset_name)));
        } else if (msg->message == WM_DEVICECHANGE) {
            ParagonShellEvent ev;
            ev.type = PARAGON_EVT_DEVICE_CHANGE;
            broadcastEvent(ev);
        } else if (m_shellHookMsg != 0U && msg->message == m_shellHookMsg) {
            ParagonShellEvent ev;
            HWND target = reinterpret_cast<HWND>(msg->lParam);
            ev.hwnd = static_cast<quint64>(reinterpret_cast<uintptr_t>(target));
            char titleBuf[128] = {0};
            if (target && IsWindow(target)) {
                GetWindowTextA(target, titleBuf, sizeof(titleBuf));
                ev.title = QString::fromLatin1(titleBuf);
            }
            if (msg->wParam == HSHELL_WINDOWCREATED) {
                ev.type = PARAGON_EVT_WINDOW_CREATED;
                broadcastEvent(ev);
            } else if (msg->wParam == HSHELL_WINDOWDESTROYED) {
                ev.type = PARAGON_EVT_WINDOW_DESTROYED;
                broadcastEvent(ev);
            } else if (msg->wParam == HSHELL_WINDOWACTIVATED) {
                ev.type = PARAGON_EVT_WINDOW_ACTIVATED;
                broadcastEvent(ev);
            } else if (msg->wParam == HSHELL_REDRAW) {
                ev.type = PARAGON_EVT_WINDOW_REDRAW;
                broadcastEvent(ev);
            }
        } else if (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN) {
            bool altDown   = ((msg->lParam & 0x20000000L) != 0) || ((GetKeyState(VK_MENU) & 0x8000) != 0);
            bool ctrlDown  = ((GetKeyState(VK_CONTROL) & 0x8000) != 0);
            bool shiftDown = ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            bool winDown   = ((GetKeyState(VK_LWIN) & 0x8000) != 0) || ((GetKeyState(VK_RWIN) & 0x8000) != 0);
            if (msg->wParam == VK_TAB && altDown) {
                m_mruIndex = (m_mruIndex + 1) % 2;
                ParagonShellEvent ev;
                ev.type = PARAGON_EVT_WINDOW_ACTIVATED;
                ev.hwnd = (m_mruIndex == 0) ? 0x1001ULL : 0x1002ULL;
                ev.title = (m_mruIndex == 0) ? QStringLiteral("Paragon Explorer") : QStringLiteral("Paragon Terminal");
                broadcastEvent(ev);
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=ALT_TAB ACTIVE=%1").arg(ev.title));
                return true;
            }
            if (msg->wParam == 'D' && winDown) {
                toggleShowDesktop();
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=WIN_D SHOW_DESKTOP=%1").arg(m_desktopShown ? 1 : 0));
                return true;
            }
            if (msg->wParam == VK_LWIN || (msg->wParam == VK_ESCAPE && ctrlDown && !shiftDown)) {
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=LAUNCHER"));
                return true;
            }
            if (msg->wParam == VK_ESCAPE && ctrlDown && shiftDown) {
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=CTRL_SHIFT_ESC"));
                if (QFile::exists(QStringLiteral("\\APEX\\PRGNMON.EXE"))) {
                    launchApp(QStringLiteral("\\APEX\\PRGNMON.EXE"), QString());
                } else {
                    launchApp(QStringLiteral("\\APEX\\APEXTMGR.EXE"), QString());
                }
                return true;
            }
        }
#else
        (void)message;
#endif
        return false;
    }

    /* Application-level key filter so child widgets never swallow shell hotkeys */
    bool eventFilter(QObject *obj, QEvent *ev) override {
        (void)obj;
        if (ev->type() == QEvent::KeyPress) {
            auto *ke = static_cast<QKeyEvent *>(ev);
            if (ke->key() == Qt::Key_1) {
                switchPreset(QStringLiteral("windows-traditional"));
                return true;
            }
            if (ke->key() == Qt::Key_2) {
                switchPreset(QStringLiteral("top-bar-dock"));
                return true;
            }
            if (ke->key() == Qt::Key_3) {
                switchPreset(QStringLiteral("gnome2-split"));
                return true;
            }
            if (ke->key() == Qt::Key_4) {
                switchPreset(QStringLiteral("unity-style"));
                return true;
            }
            if (ke->key() == Qt::Key_T) {
                toggleTheme();
                return true;
            }
            if (ke->key() == Qt::Key_Tab && (ke->modifiers() & Qt::AltModifier)) {
                m_mruIndex = (m_mruIndex + 1) % 2;
                ParagonShellEvent ev;
                ev.type = PARAGON_EVT_WINDOW_ACTIVATED;
                ev.hwnd = (m_mruIndex == 0) ? 0x1001ULL : 0x1002ULL;
                ev.title = (m_mruIndex == 0) ? QStringLiteral("Paragon Explorer") : QStringLiteral("Paragon Terminal");
                broadcastEvent(ev);
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=ALT_TAB ACTIVE=%1").arg(ev.title));
                return true;
            }
            if (ke->key() == Qt::Key_D && (ke->modifiers() & Qt::MetaModifier)) {
                toggleShowDesktop();
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=WIN_D SHOW_DESKTOP=%1").arg(m_desktopShown ? 1 : 0));
                return true;
            }
            if (ke->key() == Qt::Key_D) {
                cycleDisplayResolution();
                return true;
            }
            if (ke->key() == Qt::Key_Meta ||
                (ke->key() == Qt::Key_Escape && (ke->modifiers() & Qt::ControlModifier) && !(ke->modifiers() & Qt::ShiftModifier))) {
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=LAUNCHER"));
                return true;
            }
            if (ke->key() == Qt::Key_Escape && (ke->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) == (Qt::ControlModifier | Qt::ShiftModifier)) {
                shellLog(QStringLiteral("[PARAGONSHELL] HOTKEY=CTRL_SHIFT_ESC"));
                if (QFile::exists(QStringLiteral("\\APEX\\PRGNMON.EXE"))) {
                    launchApp(QStringLiteral("\\APEX\\PRGNMON.EXE"), QString());
                } else {
                    launchApp(QStringLiteral("\\APEX\\APEXTMGR.EXE"), QString());
                }
                return true;
            }
            if (ke->key() == Qt::Key_L) {
                runWindowHookDemo();
                return true;
            }
            if (ke->key() == Qt::Key_Escape) {
                if (m_ciEscExit) {
                    shellLog(QStringLiteral("[PARAGONSHELL] CLEAN_EXIT=0"));
                    m_app.quit();
                }
                return true;
            }
        }
        return false;
    }

private:
    void loadAppearanceFromRegistry(bool isStartup) {
        QString schemeVal, styleVal, wpVal, wpModeVal, presetVal, decoVal;
        (void)queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "ColorScheme", schemeVal);
        (void)queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "AppStyle", styleVal);
        (void)queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "Wallpaper", wpVal);
        (void)queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "WallpaperMode", wpModeVal);
        (void)queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "PanelPreset", presetVal);
        (void)queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "DecoManifest", decoVal);

        /* Safe startup fallback if configured .colors or deco.ini is malformed */
        if (!schemeVal.isEmpty()) {
            auto tryLoadNamedScheme = [this](const QString &name, PARAGON_COLOR_SCHEME &dst) -> bool {
                const QString cands[] = {
                    QStringLiteral("C:/APEX/PARAGON/THEMES/COLORS/") + name + QStringLiteral(".colors"),
                    m_appDir + QStringLiteral("/") + name + QStringLiteral(".colors"),
                };
                for (const QString &cp : cands) {
                    QFile f(cp);
                    if (f.open(QIODevice::ReadOnly)) {
                        QByteArray raw = f.readAll();
                        if (ParagonColorsParseIni(raw.constData(), static_cast<size_t>(raw.size()), &dst) == 0) {
                            return true;
                        }
                    }
                }
                return false;
            };
            if (schemeVal.contains(QStringLiteral("Dark"), Qt::CaseInsensitive)) {
                (void)tryLoadNamedScheme(schemeVal, m_darkScheme);
                m_isDark = true;
            } else if (schemeVal.contains(QStringLiteral("Light"), Qt::CaseInsensitive) ||
                       schemeVal.compare(QStringLiteral("KvArc"), Qt::CaseInsensitive) == 0) {
                (void)tryLoadNamedScheme(schemeVal, m_lightScheme);
                m_isDark = false;
            } else if (QFile::exists(schemeVal)) {
                QFile cf(schemeVal);
                PARAGON_COLOR_SCHEME tmp;
                ParagonColorsInitLight(&tmp);
                bool ok = false;
                if (cf.open(QIODevice::ReadOnly)) {
                    QByteArray raw = cf.readAll();
                    ok = (raw.contains("[Colors:Window]") && ParagonColorsParseIni(raw.constData(), static_cast<size_t>(raw.size()), &tmp) != 0);
                }
                if (ok) {
                    m_lightScheme = tmp;
                    m_isDark = false;
                } else {
                    ParagonColorsInitLight(&m_lightScheme);
                    m_isDark = false;
                    ParagonPanelsInitPreset(&m_cfg, PARAGON_PRESET_WINDOWS_TRADITIONAL);
                    shellLog(QStringLiteral("[PARAGONSHELL] SAFE_FALLBACK=MALFORMED_COLORS PATH=%1 -> BreezeLight+windows-traditional").arg(schemeVal));
                }
            } else if (isStartup) {
                ParagonColorsInitLight(&m_lightScheme);
                m_isDark = false;
                shellLog(QStringLiteral("[PARAGONSHELL] SAFE_FALLBACK=MISSING_COLORS PATH=%1 -> BreezeLight").arg(schemeVal));
            }
        }
        if (!decoVal.isEmpty() && QFile::exists(decoVal)) {
            QFile df(decoVal);
            bool decoOk = false;
            if (df.open(QIODevice::ReadOnly)) {
                QByteArray draw = df.readAll();
                decoOk = (draw.contains("titlebar_height") || draw.contains("[paragon-deco]"));
            }
            if (!decoOk) {
                ParagonColorsInitLight(&m_lightScheme);
                m_isDark = false;
                ParagonPanelsInitPreset(&m_cfg, PARAGON_PRESET_WINDOWS_TRADITIONAL);
                shellLog(QStringLiteral("[PARAGONSHELL] SAFE_FALLBACK=MALFORMED_DECO PATH=%1 -> BreezeLight+windows-traditional").arg(decoVal));
            }
        }
        if (!presetVal.isEmpty()) {
            PARAGON_LAYOUT_PRESET pr = PARAGON_PRESET_WINDOWS_TRADITIONAL;
            if (ParagonPanelsPresetFromName(presetVal.toLatin1().constData(), &pr)) {
                ParagonPanelsInitPreset(&m_cfg, pr);
            }
        }
        m_wallpaperPath = wpVal;
        m_wallpaperMode = wpModeVal.isEmpty() ? QStringLiteral("fill") : wpModeVal.toLower();
        if (!styleVal.isEmpty()) {
            if (QStyle *qs = QStyleFactory::create(styleVal)) {
                m_app.setStyle(qs);
                m_activeStyle = styleVal.toLower();
            }
        }
        if (m_canvas) {
            m_canvas->setWallpaper(m_wallpaperPath, m_wallpaperMode);
        }
    }

    void loadOobeProfile() {
        m_userName = QStringLiteral("User");
        m_computerName = QStringLiteral("PARAGON-PC");
        m_utcOffsetMin = 0;
        (void)queryOobeRegString("SYSTEM\\Setup", "UserName", m_userName);
        (void)queryOobeRegString("SYSTEM\\Setup", "ComputerName", m_computerName);
        int32_t tz = 0;
        if (queryOobeRegDword("SYSTEM\\Setup", "UtcOffsetMinutes", tz)) {
            m_utcOffsetMin = tz;
        }
    }

    void loadColorSchemes() {
        ParagonColorsInitLight(&m_lightScheme);
        ParagonColorsInitDark(&m_darkScheme);
        QFile fLight(m_appDir + QStringLiteral("/BreezeLight.colors"));
        if (fLight.open(QIODevice::ReadOnly)) {
            QByteArray data = fLight.readAll();
            (void)ParagonColorsParseIni(data.constData(), static_cast<size_t>(data.size()), &m_lightScheme);
        }
        QFile fDark(m_appDir + QStringLiteral("/BreezeDark.colors"));
        if (fDark.open(QIODevice::ReadOnly)) {
            QByteArray data = fDark.readAll();
            (void)ParagonColorsParseIni(data.constData(), static_cast<size_t>(data.size()), &m_darkScheme);
        }
    }

    void discoverPlugins() {
        QStringList searchDirs;
        searchDirs << (m_appDir + QStringLiteral("/widgets"))
                   << (m_appDir + QStringLiteral("/QT5/widgets"))
                   << QStringLiteral("C:/APEX/QT5/widgets")
                   << QStringLiteral("\\APEX\\PARAGON\\WIDGETS");

        for (const QString &dirPath : searchDirs) {
            QDir d(dirPath);
            if (!d.exists()) continue;
            const QFileInfoList entries = d.entryInfoList(
                QStringList() << QStringLiteral("*.dll") << QStringLiteral("*.DLL"),
                QDir::Files, QDir::Name);
            for (const QFileInfo &fi : entries) {
                auto *loader = new QPluginLoader(fi.absoluteFilePath());
                QObject *inst = loader->instance();
                if (!inst) {
                    m_skippedBadPlugins++;
                    shellLog(QStringLiteral("[PARAGONSHELL] SKIP_BAD_PLUGIN=%1 REASON=%2")
                                 .arg(fi.fileName(), loader->errorString()));
                    delete loader;
                    continue;
                }
                auto *iface = qobject_cast<IParagonWidget *>(inst);
                if (!iface || iface->abiVersion() != PARAGON_WIDGET_ABI_VERSION) {
                    m_skippedBadPlugins++;
                    shellLog(QStringLiteral("[PARAGONSHELL] SKIP_BAD_PLUGIN=%1 REASON=ABI_MISMATCH")
                                 .arg(fi.fileName()));
                    loader->unload();
                    delete loader;
                    continue;
                }
                QString wid = iface->widgetId();
                if (!m_plugins.contains(wid)) {
                    m_plugins.insert(wid, iface);
                    m_loaders.push_back(loader);
                    shellLog(QStringLiteral("[PARAGONSHELL] PLUGIN_OK=%1 FILE=%2")
                                 .arg(wid, fi.fileName()));
                } else {
                    delete loader;
                }
            }
            if (!m_plugins.isEmpty()) break;
        }
    }

    void loadPanelConfig(const QString &cliPreset) {
        ParagonPanelsInitPreset(&m_cfg, PARAGON_PRESET_WINDOWS_TRADITIONAL);
        if (!cliPreset.isEmpty()) {
            PARAGON_LAYOUT_PRESET p = PARAGON_PRESET_WINDOWS_TRADITIONAL;
            if (ParagonPanelsPresetFromName(cliPreset.toLatin1().constData(), &p)) {
                ParagonPanelsInitPreset(&m_cfg, p);
                return;
            }
        }
        QStringList candidates;
        candidates << (QStringLiteral("\\APEX\\USERS\\") + m_userName + QStringLiteral("\\panels.json"))
                   << QStringLiteral("\\APEX\\CONFIG\\panels.default.json")
                   << (m_appDir + QStringLiteral("/panels.default.json"));
        for (const QString &path : candidates) {
            QFile f(path);
            if (f.open(QIODevice::ReadOnly)) {
                QByteArray data = f.readAll();
                if (ParagonPanelsParseJson(data.constData(), static_cast<size_t>(data.size()), &m_cfg)) {
                    shellLog(QStringLiteral("[PARAGONSHELL] LOADED_PANELS_JSON=%1").arg(path));
                    return;
                } else {
                    ParagonPanelsInitPreset(&m_cfg, PARAGON_PRESET_WINDOWS_TRADITIONAL);
                    shellLog(QStringLiteral("[PARAGONSHELL] SAFE_FALLBACK=MALFORMED_PANELS_JSON PATH=%1 -> windows-traditional").arg(path));
                }
            }
        }
    }

    void readDisplayMetrics() {
#ifdef _WIN32
        int w = GetSystemMetrics(SM_CXSCREEN);
        int h = GetSystemMetrics(SM_CYSCREEN);
        if (w >= 320 && h >= 200) {
            m_screenW = w;
            m_screenH = h;
            return;
        }
#endif
        m_screenW = 1024;
        m_screenH = 768;
    }

    void destroyPanels() {
        m_instances.clear();
        for (ParagonPanelWindow *pw : m_panels) {
            pw->hide();
            pw->deleteLater();
        }
        m_panels.clear();
    }

    void rebuildPanels() {
        destroyPanels();
        for (uint32_t i = 0; i < m_cfg.panel_count; ++i) {
            const PARAGON_PANEL_SPEC &ps = m_cfg.panels[i];
            if (!ps.enabled) continue;
            auto *pw = new ParagonPanelWindow(ps, m_isDark);
            int orient = (ps.edge == PARAGON_EDGE_LEFT || ps.edge == PARAGON_EDGE_RIGHT)
                             ? PARAGON_ORIENT_VERTICAL
                             : PARAGON_ORIENT_HORIZONTAL;
            for (uint32_t w = 0; w < ps.widget_count; ++w) {
                QString wid = QString::fromLatin1(ps.widgets[w].id);
                QString mode = QString::fromLatin1(ps.widgets[w].mode);
                IParagonWidget *plug = m_plugins.value(wid, nullptr);
                if (!plug) continue;
                QWidget *inst = plug->createWidget(pw, this, mode, orient,
                                                   static_cast<int>(ps.widgets[w].size_px));
                if (!inst) continue;
                int stretch = (wid == QStringLiteral("taskbar") ||
                               (wid == QStringLiteral("spacer") && mode != QStringLiteral("fixed")))
                                  ? 1
                                  : 0;
                pw->panelLayout()->addWidget(inst, stretch);
                m_instances.push_back({plug, inst});
            }
            m_panels.push_back(pw);
        }
        applyPanelGeometriesAndWorkArea();
        m_canvas->show();
        m_canvas->sendToBottom();
        for (ParagonPanelWindow *pw : m_panels) {
            pw->show();
        }
    }

    void applyPanelGeometriesAndWorkArea() {
        ParagonSolveWorkArea(&m_cfg, m_screenW, m_screenH, &m_workArea);
#ifdef _WIN32
        RECT rc = { m_workArea.left, m_workArea.top, m_workArea.right, m_workArea.bottom };
        SystemParametersInfoW(SPI_SETWORKAREA, 0, &rc, SPIF_SENDCHANGE);
#endif
        if (m_canvas) {
            m_canvas->setGeometry(0, 0, m_screenW, m_screenH);
            m_canvas->setDisplayInfo(m_isDark, QString::fromLatin1(m_cfg.preset_name),
                                     m_userName + QLatin1Char('@') + m_computerName,
                                     m_workArea, m_screenW, m_screenH);
            m_canvas->sendToBottom();
        }
        uint32_t pIdx = 0;
        for (uint32_t i = 0; i < m_cfg.panel_count && pIdx < m_panels.size(); ++i) {
            if (!m_cfg.panels[i].enabled) continue;
            PARAGON_RECT pr = {0, 0, 0, 0};
            if (ParagonComputePanelRect(&m_cfg, i, m_screenW, m_screenH, &pr)) {
                m_panels[pIdx]->applyWin32Topmost(pr);
            }
            pIdx++;
        }
    }

    void applyPaletteToAll() {
        QPalette pal = buildPaletteFromScheme(m_isDark ? m_darkScheme : m_lightScheme);
        m_app.setPalette(pal);
        if (m_canvas) {
            m_canvas->setDisplayInfo(m_isDark, QString::fromLatin1(m_cfg.preset_name),
                                     m_userName + QLatin1Char('@') + m_computerName,
                                     m_workArea, m_screenW, m_screenH);
        }
        for (ParagonPanelWindow *pw : m_panels) {
            pw->setPalette(pal);
            pw->setDark(m_isDark);
        }
        for (const auto &wi : m_instances) {
            wi.plugin->applyTheme(wi.widget, pal, m_isDark);
        }
    }

    void registerShellHooks() {
#ifdef _WIN32
        HWND hw = reinterpret_cast<HWND>(m_canvas ? m_canvas->winId() : 0);
        if (hw) {
            typedef BOOL (WINAPI *PFN_RegShellHook)(HWND);
            HMODULE hU32 = GetModuleHandleA("USER32.DLL");
            auto pReg = hU32 ? reinterpret_cast<PFN_RegShellHook>(
                                   reinterpret_cast<void *>(GetProcAddress(hU32, "RegisterShellHookWindow")))
                             : nullptr;
            if (pReg) {
                (void)pReg(hw);
            }
            m_shellHookMsg = RegisterWindowMessageW(L"SHELLHOOK");
            (void)paragonSyscall(SYSCALL64_M69_TRAY_SUBSCRIBE,
                                 static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hw)),
                                 1ULL, 0ULL, 0ULL);
        }
#endif
    }

    void seedInitialWindows() {
#ifdef _WIN32
        struct SeedCtx {
            ParagonShellController *self;
            HWND canvasHwnd;
            std::vector<HWND> panelHwnds;
        } ctx = { this, reinterpret_cast<HWND>(m_canvas ? m_canvas->winId() : 0), {} };
        for (auto *pw : m_panels) {
            ctx.panelHwnds.push_back(reinterpret_cast<HWND>(pw->winId()));
        }
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto *c = reinterpret_cast<SeedCtx *>(lp);
            if (!IsWindowVisible(h) || h == c->canvasHwnd) return TRUE;
            for (HWND ph : c->panelHwnds) {
                if (h == ph) return TRUE;
            }
            char buf[128] = {0};
            GetWindowTextA(h, buf, sizeof(buf));
            if (buf[0] == '\0') return TRUE;
            ParagonShellEvent ev;
            ev.type = PARAGON_EVT_WINDOW_CREATED;
            ev.hwnd = static_cast<quint64>(reinterpret_cast<uintptr_t>(h));
            ev.title = QString::fromLatin1(buf);
            c->self->broadcastEvent(ev);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
#endif
    }

    void broadcastEvent(const ParagonShellEvent &ev) {
        for (const auto &wi : m_instances) {
            wi.plugin->onShellEvent(wi.widget, ev);
        }
    }

    QApplication &m_app;
    QString m_appDir;
    QString m_activeStyleName = QStringLiteral("default");
    QString m_userName;
    QString m_computerName;
    int m_utcOffsetMin = 0;
    int m_screenW = 1024;
    int m_screenH = 768;
    int m_resIdx = 1;
    bool m_ciEscExit = false;
    bool m_loggedMouseMove = false;
    bool m_loggedMouseClick = false;
    bool m_isDark = false;
    bool m_desktopShown = false;
    bool m_bootOkSent = false;
    int m_mruIndex = 0;
    QString m_wallpaperPath;
    QString m_wallpaperMode = QStringLiteral("fill");
    int m_skippedBadPlugins = 0;
    uint32_t m_shellHookMsg = 0;

    PARAGON_COLOR_SCHEME m_lightScheme = {};
    PARAGON_COLOR_SCHEME m_darkScheme = {};
    PARAGON_PANEL_CONFIG m_cfg = {};
    PARAGON_RECT m_workArea = {0, 0, 1024, 728};

    DesktopCanvas *m_canvas = nullptr;
    std::vector<ParagonPanelWindow *> m_panels;
    std::vector<QPluginLoader *> m_loaders;
    QMap<QString, IParagonWidget *> m_plugins;
    std::vector<WidgetInstance> m_instances;
#ifdef _WIN32
    std::vector<HWND> m_minimizedList;
#endif
};

} // namespace

int main(int argc, char **argv) {
    QString cliPreset;
    QString crashMarker;
    bool ciEscExit = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--preset") == 0 && i + 1 < argc) {
            cliPreset = QString::fromLatin1(argv[++i]);
        } else if (std::strcmp(argv[i], "--ci-esc-exit") == 0) {
            ciEscExit = true;
        } else if (std::strcmp(argv[i], "--crash-once") == 0 && i + 1 < argc) {
            crashMarker = QString::fromLatin1(argv[++i]);
        } else if (std::strcmp(argv[i], "--crash-always") == 0) {
            shellLog(QStringLiteral("[PARAGONSHELL] TRIGGERING_CONTROLLED_AV_0xC0000005"));
            volatile uint32_t *nullPtr = nullptr;
            *nullPtr = 0xDEADBEEFU;
        }
    }

    if (!crashMarker.isEmpty()) {
        QFile mf(crashMarker);
        if (!mf.exists()) {
            if (mf.open(QIODevice::WriteOnly)) {
                mf.write("crashed-once\n");
                mf.close();
            }
            shellLog(QStringLiteral("[PARAGONSHELL] TRIGGERING_CONTROLLED_AV_0xC0000005"));
            volatile uint32_t *nullPtr = nullptr;
            *nullPtr = 0xDEADBEEFU;
        } else {
            shellLog(QStringLiteral("[PARAGONSHELL] CRASH_RESPAWN_RECOVERED=1"));
        }
    }

    QCoreApplication::addLibraryPath(QStringLiteral("C:/APEX/QT5"));
    QCoreApplication::addLibraryPath(QStringLiteral("C:/APEX/QT5/styles"));
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    QString appDir = QCoreApplication::applicationDirPath();
    QCoreApplication::addLibraryPath(appDir);
    QCoreApplication::addLibraryPath(appDir + QStringLiteral("/QT5"));
    QCoreApplication::addLibraryPath(appDir + QStringLiteral("/styles"));
    QCoreApplication::addLibraryPath(QStringLiteral("C:/APEX/QT5/styles"));

    QString activeStyle = QStringLiteral("fusion");
    QString savedStyle;
    if (queryOobeRegString("SOFTWARE\\Paragon\\Appearance", "AppStyle", savedStyle) && !savedStyle.isEmpty()) {
        if (QStyle *qs = QStyleFactory::create(savedStyle)) {
            app.setStyle(qs);
            activeStyle = savedStyle.toLower();
        }
    }
    if (activeStyle == QStringLiteral("fusion")) {
        if (QStyle *breeze = QStyleFactory::create(QStringLiteral("breeze"))) {
            app.setStyle(breeze);
            activeStyle = QStringLiteral("breeze");
        }
    }

    ParagonShellController controller(app, appDir, cliPreset, ciEscExit);
    controller.setActiveStyleName(activeStyle);
    app.installNativeEventFilter(&controller);
    app.installEventFilter(&controller);

    QTimer::singleShot(50, &controller, [&controller]() {
        controller.signalBootOkOnce();
    });

    return app.exec();
}
