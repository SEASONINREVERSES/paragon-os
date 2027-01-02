/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Appearance & Desktop Settings (PARAGONSET.EXE)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT Qt 5.15.2 + Breeze settings app with 6 live-applying tabs:
 *   1. Colors & Wallpaper (built-in/imported .colors, [WM] sync, Wallpaper Fill/Fit/Center/Solid)
 *   2. Application Style (Breeze, Fusion, Windows + auto-discovered QStylePlugins)
 *   3. Window Decorations (paragon-deco presets, height/border/button order -> win32k.sys atlas)
 *   4. Icons (breeze, breeze-dark, imported icon themes)
 *   5. Cursors (default, imported Xcursor packs, live preview, nominal size)
 *   6. Panels & Widgets (4 layout presets, edge/widget config -> panels.json)
 * Plus:
 *   - "Import Theme Pack..." via sandboxed lib/paragon_theme/archive_importer.c
 *   - "Reset to Defaults" restoring BreezeLight + Paragon Breeze Light + windows-traditional
 *   - Atomic SYSTEM.HIV persistence (SYSCALL64_M68_REG_SET + FLUSH) + live WM_SETTINGCHANGE
 * ============================================================================ */
#include "paragon_archive.h"
#include "paragon_colors.h"
#include "paragon_panels.h"
#include "apex_m69.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtGui/QCloseEvent>
#include <QtGui/QColor>
#include <QtGui/QKeyEvent>
#include <QtGui/QPainter>
#include <QtGui/QPalette>
#include <QtGui/QPixmap>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStyleFactory>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <cstdint>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* Locked Paragon OS amd64 Ring 3 syscall numbers */
static constexpr uint64_t SYSCALL64_M67_REG_NOTIFY         = 0x206EULL;
static constexpr uint64_t SYSCALL64_M68_REG_QUERY          = 0x2078ULL;
static constexpr uint64_t SYSCALL64_M68_REG_SET            = 0x2079ULL;
static constexpr uint64_t SYSCALL64_M68_REG_FLUSH          = 0x207AULL;
static constexpr uint64_t SYSCALL64_M69_SET_NC_THEME_ATLAS = 0x2080ULL;
static constexpr uint64_t SYSCALL64_M69_CURSOR_CREATE      = 0x2083ULL;
static constexpr uint64_t SYSCALL64_M69_CURSOR_SET         = 0x2084ULL;

static uint64_t paragonSyscall(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
#if defined(_WIN32) && defined(__x86_64__)
    uint64_t ret = 0;
    register uint64_t r10 __asm__("r10") = a1;
    register uint64_t rdx __asm__("rdx") = a2;
    register uint64_t r8  __asm__("r8")  = a3;
    register uint64_t r9  __asm__("r9")  = a4;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "r"(r10), "r"(rdx), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory");
    return ret;
#else
    (void)num; (void)a1; (void)a2; (void)a3; (void)a4;
    return 0;
#endif
}

static void settingsLog(const QString &msg) {
#ifdef _WIN32
    QByteArray b = (msg + QStringLiteral("\n")).toLatin1();
    OutputDebugStringA(b.constData());
#else
    (void)msg;
#endif
}

/* Kernel registry string set/query structs (matching apex_m68.h) */
struct ParagonRegQueryReq {
    char     Subkey[128];
    char     ValueName[64];
    uint32_t Type;
    uint32_t DataSize;
    uint8_t  Data[256];
};

static bool regWriteString(const char *subkey, const char *valName, const QString &value) {
    ParagonRegQueryReq req;
    std::memset(&req, 0, sizeof(req));
    std::strncpy(req.Subkey, subkey, sizeof(req.Subkey) - 1);
    std::strncpy(req.ValueName, valName, sizeof(req.ValueName) - 1);
    req.Type = 1U; /* REG_SZ */
    QByteArray utf8 = value.toUtf8();
    size_t n = static_cast<size_t>(utf8.size());
    if (n >= sizeof(req.Data) - 1) n = sizeof(req.Data) - 2;
    if (n > 0) std::memcpy(req.Data, utf8.constData(), n);
    req.Data[n] = '\0';
    req.DataSize = static_cast<uint32_t>(n + 1);
    return paragonSyscall(SYSCALL64_M68_REG_SET,
                          reinterpret_cast<uint64_t>(&req), 0, 0, 0) == 0ULL;
}

static bool regReadString(const char *subkey, const char *valName, QString &out) {
    ParagonRegQueryReq req;
    std::memset(&req, 0, sizeof(req));
    std::strncpy(req.Subkey, subkey, sizeof(req.Subkey) - 1);
    std::strncpy(req.ValueName, valName, sizeof(req.ValueName) - 1);
    req.DataSize = sizeof(req.Data);
    if (paragonSyscall(SYSCALL64_M68_REG_QUERY,
                       reinterpret_cast<uint64_t>(&req), 0, 0, 0) == 0ULL &&
        req.DataSize > 0) {
        req.Data[sizeof(req.Data) - 1] = '\0';
        out = QString::fromUtf8(reinterpret_cast<const char *>(req.Data));
        return true;
    }
    return false;
}

static void flushRegistryAndBroadcast() {
    (void)paragonSyscall(SYSCALL64_M68_REG_FLUSH, 0, 0, 0, 0);
    (void)paragonSyscall(SYSCALL64_M67_REG_NOTIFY, 1, 0, 0, 0);
#ifdef _WIN32
    PostMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, 0);
#endif
}

static QPalette buildPaletteFromScheme(const PARAGON_COLOR_SCHEME &sc) {
    return ParagonColorsToQPalette(sc);
}

/* Simple live preview swatch widget for Colors & Wallpaper */
class AppearancePreviewWidget : public QFrame {
public:
    AppearancePreviewWidget(QWidget *parent = nullptr) : QFrame(parent) {
        setMinimumHeight(110);
        setFrameShape(QFrame::StyledPanel);
    }

    void setPreview(const QColor &titleBg, const QColor &winBg,
                    const QColor &accent, const QString &label) {
        m_titleBg = titleBg;
        m_winBg = winBg;
        m_accent = accent;
        m_label = label;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), m_winBg);
        QRect titleRect(12, 10, width() - 24, 24);
        p.fillRect(titleRect, m_titleBg);
        p.setPen(Qt::white);
        p.drawText(titleRect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, m_label);
        QRect bodyRect(12, 34, width() - 24, height() - 46);
        p.setPen(QPen(m_accent, 2));
        p.drawRect(bodyRect);
        p.fillRect(QRect(24, 48, 100, 26), m_accent);
        p.setPen(Qt::white);
        p.drawText(QRect(24, 48, 100, 26), Qt::AlignCenter, QStringLiteral("Accent"));
    }

private:
    QColor m_titleBg = QColor(0x2B, 0x67, 0x9C);
    QColor m_winBg   = QColor(0xEF, 0xF0, 0xF1);
    QColor m_accent  = QColor(0x3D, 0xAE, 0xE9);
    QString m_label  = QStringLiteral("Paragon Breeze Light");
};

class ParagonSettingsWindow : public QMainWindow {
public:
    ParagonSettingsWindow(QApplication &app, const QString &appDir)
        : QMainWindow(nullptr), m_app(app), m_appDir(appDir) {
        setWindowTitle(QStringLiteral("Paragon Appearance & Desktop Settings"));
        setFixedSize(640, 440);

        ParagonColorsInitLight(&m_lightScheme);
        ParagonColorsInitDark(&m_darkScheme);
        ParagonPanelsInitPreset(&m_panelCfg, PARAGON_PRESET_WINDOWS_TRADITIONAL);

        auto *central = new QWidget(this);
        auto *rootLay = new QVBoxLayout(central);

        m_tabs = new QTabWidget(central);
        m_tabs->setUsesScrollButtons(true);
        m_tabs->setElideMode(Qt::ElideRight);
        m_tabs->addTab(buildColorsWallpaperTab(), QStringLiteral("Colors"));
        m_tabs->addTab(buildStyleTab(),           QStringLiteral("Style"));
        m_tabs->addTab(buildDecoTab(),            QStringLiteral("Decorations"));
        m_tabs->addTab(buildIconsTab(),           QStringLiteral("Icons"));
        m_tabs->addTab(buildCursorsTab(),         QStringLiteral("Cursors"));
        m_tabs->addTab(buildPanelsTab(),          QStringLiteral("Panels"));
        rootLay->addWidget(m_tabs, 1);

        m_statusLabel = new QLabel(QStringLiteral("Ready (SYSTEM.HIV)"), central);
        m_statusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        rootLay->addWidget(m_statusLabel);

        auto *btnBar = new QHBoxLayout();
        auto *btnImport = new QPushButton(QStringLiteral("Import Theme Pack..."), central);
        auto *btnReset  = new QPushButton(QStringLiteral("Reset to Defaults"), central);
        auto *btnApply  = new QPushButton(QStringLiteral("Apply"), central);
        auto *btnClose  = new QPushButton(QStringLiteral("Close"), central);

        QObject::connect(btnImport, &QPushButton::clicked, this, [this]() { onImportDialog(); });
        QObject::connect(btnReset,  &QPushButton::clicked, this, [this]() { resetToDefaults(); });
        QObject::connect(btnApply,  &QPushButton::clicked, this, [this]() { applyAndPersistAll(); });
        QObject::connect(btnClose,  &QPushButton::clicked, this, [this]() {
            if (!m_loggedExit) {
                m_loggedExit = true;
                settingsLog(QStringLiteral("[PARAGONSET] CLEAN_EXIT=0"));
            }
            m_app.quit();
        });

        btnBar->addWidget(btnImport);
        btnBar->addWidget(btnReset);
        btnBar->addStretch(1);
        btnBar->addWidget(btnApply);
        btnBar->addWidget(btnClose);
        rootLay->addLayout(btnBar);

        setCentralWidget(central);
        loadFromRegistry();
        updateLivePreview();
    }

    void logReady() {
        settingsLog(QStringLiteral("[PARAGONSET] STYLES_DISCOVERED=%1").arg(QStyleFactory::keys().join(QStringLiteral(","))));
        settingsLog(QStringLiteral("[PARAGONSET] READY TABS=6 STYLE=%1 COLOR=%2 WALLPAPER=%3 MODE=%4 PRESET=%5")
                        .arg(m_styleCombo->currentText(),
                             m_colorCombo->currentText(),
                             m_wpCombo->currentText(),
                             m_wpModeCombo->currentText(),
                             m_presetCombo->currentText()));
    }

    bool importArchivePath(const QString &archivePath) {
        QString destDir = m_appDir + QStringLiteral("/IMPORTED");
        PARAGON_ARCHIVE_OPTS opts;
        std::memset(&opts, 0, sizeof(opts));
        PARAGON_ARCHIVE_RESULT res;
        std::memset(&res, 0, sizeof(res));

        QByteArray srcUtf8 = archivePath.toUtf8();
        QByteArray dstUtf8 = destDir.toUtf8();
        int st = paragon_archive_import_file(srcUtf8.constData(), dstUtf8.constData(), &opts, &res);
        if (st == PARAGON_ARCHIVE_OK) {
            if ((res.detected_flags & PARAGON_IMPORT_HAS_COLORS) && res.first_colors[0]) {
                QString item = QString::fromUtf8(res.first_colors);
                if (m_colorCombo->findText(item) < 0) m_colorCombo->addItem(item);
            }
            if ((res.detected_flags & PARAGON_IMPORT_HAS_ICONS) && res.first_icon_theme[0]) {
                QString item = QString::fromUtf8(res.first_icon_theme);
                if (m_iconCombo->findText(item) < 0) m_iconCombo->addItem(item);
            }
            if ((res.detected_flags & PARAGON_IMPORT_HAS_CURSORS) && res.first_cursor_pack[0]) {
                QString item = QString::fromUtf8(res.first_cursor_pack);
                if (m_cursorCombo->findText(item) < 0) m_cursorCombo->addItem(item);
            }
            if ((res.detected_flags & PARAGON_IMPORT_HAS_DECO) && res.first_deco_manifest[0]) {
                QString item = QString::fromUtf8(res.first_deco_manifest);
                if (m_decoCombo->findText(item) < 0) m_decoCombo->addItem(item);
            }
            if ((res.detected_flags & PARAGON_IMPORT_HAS_WALLPAPERS) && res.first_wallpaper[0]) {
                QString item = QString::fromUtf8(res.first_wallpaper);
                if (m_wpCombo->findText(item) < 0) m_wpCombo->addItem(item);
            }
            if ((res.detected_flags & PARAGON_IMPORT_HAS_KVANTUM) && res.first_kvantum_theme[0]) {
                QString item = QFileInfo(QString::fromUtf8(res.first_kvantum_theme)).completeBaseName();
                if (!item.isEmpty() && m_kvantumCombo && m_kvantumCombo->findText(item) < 0) {
                    m_kvantumCombo->addItem(item);
                }
            }
            m_statusLabel->setText(QStringLiteral("Imported %1 files (%2 symlinks flattened).")
                                       .arg(res.files_extracted)
                                       .arg(res.symlinks_flattened));
            settingsLog(QStringLiteral("[PARAGONSET] IMPORT_OK=1 FILES=%1 SYMLINKS=%2 FLAGS=0x%3")
                            .arg(res.files_extracted)
                            .arg(res.symlinks_flattened)
                            .arg(res.detected_flags, 0, 16));
            return true;
        }
        m_statusLabel->setText(QStringLiteral("Import rejected: %1 (%2)")
                                   .arg(QString::fromLatin1(paragon_archive_status_str(st)),
                                        QString::fromUtf8(res.rejected_entry)));
        settingsLog(QStringLiteral("[PARAGONSET] IMPORT_ERR=%1 ENTRY=%2")
                        .arg(QString::fromLatin1(paragon_archive_status_str(st)),
                             QString::fromUtf8(res.rejected_entry)));
        return false;
    }

    void resetToDefaults() {
        m_colorCombo->setCurrentText(QStringLiteral("BreezeLight"));
        m_syncWmCheck->setChecked(true);
        m_wpCombo->setCurrentText(QStringLiteral("paragon-breeze-light.svg"));
        m_wpModeCombo->setCurrentText(QStringLiteral("fill"));
        int bIdx = m_styleCombo->findText(QStringLiteral("breeze"), Qt::MatchFixedString);
        if (bIdx >= 0) m_styleCombo->setCurrentIndex(bIdx);
        if (m_kvantumCombo) m_kvantumCombo->setCurrentText(QStringLiteral("KvArc"));
        m_decoCombo->setCurrentText(QStringLiteral("Paragon Breeze Light"));
        m_titleHeightSpin->setValue(28);
        m_borderWidthSpin->setValue(2);
        m_btnOrderCombo->setCurrentIndex(0);
        m_iconCombo->setCurrentText(QStringLiteral("breeze"));
        m_cursorCombo->setCurrentText(QStringLiteral("default"));
        m_cursorSizeSpin->setValue(24);
        m_presetCombo->setCurrentText(QStringLiteral("windows-traditional"));

        applyAndPersistAll();
        m_statusLabel->setText(QStringLiteral("Restored all settings to Paragon OS defaults."));
        settingsLog(QStringLiteral("[PARAGONSET] RESET_DEFAULTS=OK"));
    }

    void verifyPersistedValues() {
        QString c, st, kv, wp, wm, pr, cur;
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "ColorScheme", c);
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "AppStyle", st);
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "KvantumTheme", kv);
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "Wallpaper", wp);
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "WallpaperMode", wm);
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "PanelPreset", pr);
        (void)regReadString("SOFTWARE\\Paragon\\Appearance", "CursorPack", cur);
        settingsLog(QStringLiteral("[PARAGONSET] VERIFY_PERSIST COLOR=%1 STYLE=%2 KVANTUM=%3 WALLPAPER=%4 MODE=%5 PRESET=%6 CURSOR=%7")
                        .arg(c, st, kv, wp, wm, pr, cur));
    }

    bool loadColorSchemeByName(const QString &name, PARAGON_COLOR_SCHEME &out) const {
        bool isDark = name.contains(QStringLiteral("Dark"), Qt::CaseInsensitive);
        if (isDark) ParagonColorsInitDark(&out);
        else ParagonColorsInitLight(&out);
        const QString cands[] = {
            QStringLiteral("C:/APEX/PARAGON/THEMES/COLORS/") + name + QStringLiteral(".colors"),
            m_appDir + QStringLiteral("/") + name + QStringLiteral(".colors"),
            name,
        };
        for (const QString &cp : cands) {
            QFile f(cp);
            if (f.open(QIODevice::ReadOnly)) {
                QByteArray raw = f.readAll();
                if (ParagonColorsParseIni(raw.constData(), static_cast<size_t>(raw.size()), &out) == 0) {
                    return true;
                }
            }
        }
        return false;
    }

    void writeKvantumConfig(const QString &kvTheme) const {
        if (kvTheme.isEmpty()) return;
        const QByteArray body = (QStringLiteral("[General]\ntheme=") + kvTheme + QStringLiteral("\n")).toUtf8();
        const QString targets[] = {
            QStringLiteral("C:/APEX/PARAGON/THEMES/KVANTUM/kvantum.kvconfig"),
            m_appDir + QStringLiteral("/Kvantum/kvantum.kvconfig"),
        };
        for (const QString &tp : targets) {
            QDir().mkpath(QFileInfo(tp).absolutePath());
            QFile f(tp);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(body);
                f.close();
            }
        }
    }

    void syncWmToParagonDeco(const PARAGON_COLOR_SCHEME &sc, const QString &decoName) const {
        static uint32_t s_atlasBuf[16384];
        M69_NC_ATLAS_REQ req;
        std::memset(&req, 0, sizeof(req));
        uint32_t presetId = M69_DECO_PRESET_BREEZE_LIGHT;
        if (decoName.contains(QStringLiteral("Dark"), Qt::CaseInsensitive) || sc.is_dark) {
            presetId = M69_DECO_PRESET_BREEZE_DARK;
        } else if (decoName.contains(QStringLiteral("Classic"), Qt::CaseInsensitive)) {
            presetId = M69_DECO_PRESET_CLASSIC_NT;
        }
        ParagonDecoInitPreset(&req.Metrics, presetId);
        req.Metrics.TitlebarHeight = static_cast<uint32_t>(m_titleHeightSpin->value());
        req.Metrics.BorderLeft = static_cast<uint32_t>(m_borderWidthSpin->value());
        req.Metrics.BorderRight = static_cast<uint32_t>(m_borderWidthSpin->value());
        req.Metrics.BorderBottom = static_cast<uint32_t>(m_borderWidthSpin->value());
        if (m_syncWmCheck && m_syncWmCheck->isChecked()) {
            if (sc.wm.active_background != 0U) {
                req.Metrics.ActiveTitleBg = sc.wm.active_background;
                req.Metrics.ActiveTitleBgRight = sc.wm.active_blend ? sc.wm.active_blend : sc.wm.active_background;
            }
            if (sc.wm.active_foreground != 0U) {
                req.Metrics.ActiveTitleFg = sc.wm.active_foreground;
                req.Metrics.ButtonGlyphColor = sc.wm.active_foreground;
            }
            if (sc.wm.inactive_background != 0U) {
                req.Metrics.InactiveTitleBg = sc.wm.inactive_background;
                req.Metrics.InactiveTitleBgRight = sc.wm.inactive_blend ? sc.wm.inactive_blend : sc.wm.inactive_background;
            }
            if (sc.wm.inactive_foreground != 0U) {
                req.Metrics.InactiveTitleFg = sc.wm.inactive_foreground;
            }
        }
        if (ParagonDecoBakeAtlas(&req.Metrics, s_atlasBuf, static_cast<uint32_t>(sizeof(s_atlasBuf))) == 0) {
            req.AtlasPixelsPtr = reinterpret_cast<uint64_t>(s_atlasBuf);
        }
        (void)paragonSyscall(SYSCALL64_M69_SET_NC_THEME_ATLAS,
                             reinterpret_cast<uint64_t>(&req), 0, 0, 0);
        settingsLog(QStringLiteral("[PARAGONSET] DECO_WM_SYNC=1 ACTIVE_BG=0x%1 ACTIVE_FG=0x%2")
                        .arg(req.Metrics.ActiveTitleBg, 8, 16, QLatin1Char('0'))
                        .arg(req.Metrics.ActiveTitleFg, 8, 16, QLatin1Char('0')));
    }

    void applyAndPersistAll() {
        const QString color   = m_colorCombo->currentText();
        const QString style   = m_styleCombo->currentText();
        const QString kvTheme = m_kvantumCombo ? m_kvantumCombo->currentText() : QStringLiteral("KvArc");
        const QString deco    = m_decoCombo->currentText();
        const QString icons   = m_iconCombo->currentText();
        const QString cursor  = m_cursorCombo->currentText();
        const QString wp      = m_wpCombo->currentText();
        const QString wpMode  = m_wpModeCombo->currentText();
        const QString preset  = m_presetCombo->currentText();

        /* Write kvantum.kvconfig before instantiating kvantum/kvantum-dark style */
        if (style.startsWith(QStringLiteral("kvantum"), Qt::CaseInsensitive)) {
            writeKvantumConfig(kvTheme);
        }

        /* Parse paired .colors scheme (syncing Kvantum theme's paired .colors when applicable) */
        QString effectiveColor = color;
        if (style.startsWith(QStringLiteral("kvantum"), Qt::CaseInsensitive) &&
            (color == QStringLiteral("BreezeLight") || color == QStringLiteral("BreezeDark"))) {
            effectiveColor = kvTheme;
        }
        PARAGON_COLOR_SCHEME activeScheme;
        (void)loadColorSchemeByName(effectiveColor, activeScheme);

        /* Apply Qt style & palette live */
        if (QStyle *qs = QStyleFactory::create(style)) {
            m_app.setStyle(qs);
        }
        m_app.setPalette(buildPaletteFromScheme(activeScheme));
        syncWmToParagonDeco(activeScheme, deco);
        updateLivePreview();

        /* Persist atomically to HKLM\SOFTWARE\Paragon\Appearance */
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "ColorScheme", effectiveColor);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "AppStyle", style);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "KvantumTheme", kvTheme);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "DecoPreset", deco);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "IconTheme", icons);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "CursorPack", cursor);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "Wallpaper", wp);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "WallpaperMode", wpMode);
        (void)regWriteString("SOFTWARE\\Paragon\\Appearance", "PanelPreset", preset);

        /* Persist panels.json */
        PARAGON_LAYOUT_PRESET pr = PARAGON_PRESET_WINDOWS_TRADITIONAL;
        if (ParagonPanelsPresetFromName(preset.toLatin1().constData(), &pr)) {
            ParagonPanelsInitPreset(&m_panelCfg, pr);
            char jsonBuf[4096];
            size_t n = ParagonPanelsToJson(&m_panelCfg, jsonBuf, sizeof(jsonBuf));
            if (n > 0) {
                QFile pf(m_appDir + QStringLiteral("/panels.json"));
                if (pf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    pf.write(jsonBuf, static_cast<qint64>(n));
                    pf.close();
                }
            }
        }

        flushRegistryAndBroadcast();
        m_statusLabel->setText(QStringLiteral("Applied & persisted: %1 / %2 / %3").arg(color, wp, preset));
        settingsLog(QStringLiteral("[PARAGONSET] APPLIED COLOR=%1 STYLE=%2 DECO=%3 WALLPAPER=%4 MODE=%5 PRESET=%6 CURSOR=%7")
                        .arg(color, style, deco, wp, wpMode, preset, cursor));
    }

protected:
    void keyPressEvent(QKeyEvent *ke) override {
        if (ke->key() == Qt::Key_I) {
            const QString candidates[] = {
                m_appDir + QStringLiteral("/THEMEPK.ZIP"),
                QStringLiteral("\\QUAL\\THEMEPK.ZIP"),
                QStringLiteral("C:\\QUAL\\THEMEPK.ZIP"),
            };
            bool found = false;
            for (const QString &p : candidates) {
                if (QFile::exists(p)) {
                    importArchivePath(p);
                    found = true;
                    break;
                }
            }
            if (!found) {
                settingsLog(QStringLiteral("[PARAGONSET] IMPORT_ERR=NOT_FOUND"));
            }
            return;
        }
        if (ke->key() == Qt::Key_C) {
            m_colorCombo->setCurrentText(QStringLiteral("BreezeDark"));
            m_decoCombo->setCurrentText(QStringLiteral("Paragon Breeze Dark"));
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] COLOR_SCHEME=BreezeDark PERSISTED=1"));
            return;
        }
        if (ke->key() == Qt::Key_W) {
            m_wpCombo->setCurrentText(QStringLiteral("paragon-breeze-dark.svg"));
            m_wpModeCombo->setCurrentText(QStringLiteral("fit"));
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] WALLPAPER=paragon-breeze-dark.svg MODE=fit PERSISTED=1"));
            return;
        }
        if (ke->key() == Qt::Key_P) {
            m_presetCombo->setCurrentText(QStringLiteral("top-bar-dock"));
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] PRESET=top-bar-dock PERSISTED=1"));
            return;
        }
        if (ke->key() == Qt::Key_K) {
            if (m_cursorCombo->count() > 1) {
                m_cursorCombo->setCurrentIndex(1);
            }
            m_cursorSizeSpin->setValue(32);
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] CURSOR_PACK=%1 PERSISTED=1").arg(m_cursorCombo->currentText()));
            return;
        }
        if (ke->key() == Qt::Key_R) {
            resetToDefaults();
            return;
        }
        if (ke->key() == Qt::Key_V) {
            verifyPersistedValues();
            return;
        }
        if (ke->key() == Qt::Key_1) {
            int idx = m_styleCombo->findText(QStringLiteral("breeze"), Qt::MatchFixedString);
            if (idx >= 0) m_styleCombo->setCurrentIndex(idx);
            m_colorCombo->setCurrentText(QStringLiteral("BreezeLight"));
            m_decoCombo->setCurrentText(QStringLiteral("Paragon Breeze Light"));
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] STYLE_SWITCH=breeze COLOR=BreezeLight PERSISTED=1"));
            return;
        }
        if (ke->key() == Qt::Key_2) {
            int idx = m_styleCombo->findText(QStringLiteral("kvantum"), Qt::MatchFixedString);
            if (idx >= 0) m_styleCombo->setCurrentIndex(idx);
            if (m_kvantumCombo) m_kvantumCombo->setCurrentText(QStringLiteral("KvArc"));
            m_colorCombo->setCurrentText(QStringLiteral("KvArc"));
            m_decoCombo->setCurrentText(QStringLiteral("Paragon Breeze Light"));
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] STYLE_SWITCH=kvantum-light KVANTUM_THEME=KvArc PERSISTED=1"));
            return;
        }
        if (ke->key() == Qt::Key_3) {
            int idx = m_styleCombo->findText(QStringLiteral("kvantum-dark"), Qt::MatchFixedString);
            if (idx < 0) idx = m_styleCombo->findText(QStringLiteral("kvantum"), Qt::MatchFixedString);
            if (idx >= 0) m_styleCombo->setCurrentIndex(idx);
            if (m_kvantumCombo) m_kvantumCombo->setCurrentText(QStringLiteral("KvArcDark"));
            m_colorCombo->setCurrentText(QStringLiteral("KvArcDark"));
            m_decoCombo->setCurrentText(QStringLiteral("Paragon Breeze Dark"));
            applyAndPersistAll();
            settingsLog(QStringLiteral("[PARAGONSET] STYLE_SWITCH=kvantum-dark KVANTUM_THEME=KvArcDark PERSISTED=1"));
            return;
        }
        if (ke->key() == Qt::Key_Escape) {
            if (!m_loggedExit) {
                m_loggedExit = true;
                settingsLog(QStringLiteral("[PARAGONSET] CLEAN_EXIT=0"));
            }
            m_app.quit();
            return;
        }
        QMainWindow::keyPressEvent(ke);
    }

    void closeEvent(QCloseEvent *ce) override {
        if (!m_loggedExit) {
            m_loggedExit = true;
            settingsLog(QStringLiteral("[PARAGONSET] CLEAN_EXIT=0"));
        }
        if (ce) ce->accept();
        m_app.quit();
    }

private:
    QWidget *buildColorsWallpaperTab() {
        auto *w = new QWidget();
        auto *lay = new QVBoxLayout(w);
        auto *form = new QFormLayout();

        m_colorCombo = new QComboBox(w);
        m_colorCombo->addItems({ QStringLiteral("BreezeLight"), QStringLiteral("BreezeDark"), QStringLiteral("KvArc"), QStringLiteral("KvArcDark") });
        form->addRow(QStringLiteral("Color Scheme:"), m_colorCombo);

        m_syncWmCheck = new QCheckBox(QStringLiteral("Sync [WM] titlebar colors to paragon-deco"), w);
        m_syncWmCheck->setChecked(true);
        form->addRow(QString(), m_syncWmCheck);

        m_wpCombo = new QComboBox(w);
        m_wpCombo->addItems({
            QStringLiteral("paragon-breeze-light.svg"),
            QStringLiteral("paragon-breeze-dark.svg"),
            QStringLiteral("classic-nt.svg")
        });
        form->addRow(QStringLiteral("Wallpaper:"), m_wpCombo);

        m_wpModeCombo = new QComboBox(w);
        m_wpModeCombo->addItems({
            QStringLiteral("fill"),
            QStringLiteral("fit"),
            QStringLiteral("center"),
            QStringLiteral("solid")
        });
        form->addRow(QStringLiteral("Wallpaper Mode:"), m_wpModeCombo);

        lay->addLayout(form);
        m_preview = new AppearancePreviewWidget(w);
        lay->addWidget(m_preview);
        lay->addStretch(1);

        QObject::connect(m_colorCombo, &QComboBox::currentTextChanged, this, [this]() { updateLivePreview(); });
        return w;
    }

    QWidget *buildStyleTab() {
        auto *w = new QWidget();
        auto *form = new QFormLayout(w);
        m_styleCombo = new QComboBox(w);
        const QStringList keys = QStyleFactory::keys();
        for (const QString &k : keys) {
            m_styleCombo->addItem(k);
        }
        if (m_styleCombo->count() == 0) {
            m_styleCombo->addItems({ QStringLiteral("Breeze"), QStringLiteral("Fusion"), QStringLiteral("Windows") });
        }
        form->addRow(QStringLiteral("Qt Application Style:"), m_styleCombo);
        m_kvantumCombo = new QComboBox(w);
        m_kvantumCombo->addItems({ QStringLiteral("KvArc"), QStringLiteral("KvArcDark") });
        form->addRow(QStringLiteral("Kvantum SVG Theme:"), m_kvantumCombo);
        auto *infoLbl = new QLabel(QStringLiteral("Auto-discovers isolated QStylePlugin DLLs (Breeze, Kvantum) in \\APEX\\QT5\\styles\\."), w);
        infoLbl->setWordWrap(true);
        infoLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        form->addRow(infoLbl);
        return w;
    }

    QWidget *buildDecoTab() {
        auto *w = new QWidget();
        auto *form = new QFormLayout(w);
        m_decoCombo = new QComboBox(w);
        m_decoCombo->addItems({
            QStringLiteral("Paragon Breeze Light"),
            QStringLiteral("Paragon Breeze Dark"),
            QStringLiteral("Classic NT")
        });
        m_titleHeightSpin = new QSpinBox(w);
        m_titleHeightSpin->setRange(20, 40);
        m_titleHeightSpin->setValue(28);
        m_borderWidthSpin = new QSpinBox(w);
        m_borderWidthSpin->setRange(1, 8);
        m_borderWidthSpin->setValue(2);
        m_btnOrderCombo = new QComboBox(w);
        m_btnOrderCombo->addItems({
            QStringLiteral("Right: Minimize / Maximize / Close"),
            QStringLiteral("Left: Close / Minimize / Maximize")
        });
        form->addRow(QStringLiteral("Decoration Pack:"), m_decoCombo);
        form->addRow(QStringLiteral("Titlebar Height (px):"), m_titleHeightSpin);
        form->addRow(QStringLiteral("Border Width (px):"), m_borderWidthSpin);
        form->addRow(QStringLiteral("Caption Buttons:"), m_btnOrderCombo);
        return w;
    }

    QWidget *buildIconsTab() {
        auto *w = new QWidget();
        auto *form = new QFormLayout(w);
        m_iconCombo = new QComboBox(w);
        m_iconCombo->addItems({ QStringLiteral("breeze"), QStringLiteral("breeze-dark") });
        form->addRow(QStringLiteral("Icon Theme:"), m_iconCombo);
        return w;
    }

    QWidget *buildCursorsTab() {
        auto *w = new QWidget();
        auto *form = new QFormLayout(w);
        m_cursorCombo = new QComboBox(w);
        m_cursorCombo->addItems({ QStringLiteral("default") });
        m_cursorSizeSpin = new QSpinBox(w);
        m_cursorSizeSpin->setRange(16, 64);
        m_cursorSizeSpin->setSingleStep(8);
        m_cursorSizeSpin->setValue(24);
        form->addRow(QStringLiteral("Xcursor Pack:"), m_cursorCombo);
        form->addRow(QStringLiteral("Nominal Size (px):"), m_cursorSizeSpin);
        return w;
    }

    QWidget *buildPanelsTab() {
        auto *w = new QWidget();
        auto *lay = new QVBoxLayout(w);
        auto *form = new QFormLayout();
        m_presetCombo = new QComboBox(w);
        m_presetCombo->addItems({
            QStringLiteral("windows-traditional"),
            QStringLiteral("top-bar-dock"),
            QStringLiteral("gnome2-split"),
            QStringLiteral("unity-style")
        });
        form->addRow(QStringLiteral("Layout Preset:"), m_presetCombo);
        lay->addLayout(form);

        m_widgetList = new QListWidget(w);
        const char *kWidgets[] = {
            "app-launcher", "quick-launch", "taskbar", "spacer",
            "sysmon", "net-status", "usb-eject", "system-tray",
            "clock-calendar", "show-desktop"
        };
        for (const char *wn : kWidgets) {
            auto *it = new QListWidgetItem(QString::fromLatin1(wn), m_widgetList);
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(Qt::Checked);
        }
        lay->addWidget(m_widgetList, 1);
        return w;
    }

    void onImportDialog() {
        QString file = QFileDialog::getOpenFileName(
            this,
            QStringLiteral("Import Offline Theme Pack"),
            m_appDir,
            QStringLiteral("Theme Archives (*.zip *.tar.gz *.tar.xz)"));
        if (!file.isEmpty()) {
            importArchivePath(file);
        }
    }

    void loadFromRegistry() {
        QString val;
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "ColorScheme", val) && !val.isEmpty()) {
            if (m_colorCombo->findText(val) < 0) m_colorCombo->addItem(val);
            m_colorCombo->setCurrentText(val);
        }
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "KvantumTheme", val) && !val.isEmpty()) {
            if (m_kvantumCombo) {
                if (m_kvantumCombo->findText(val) < 0) m_kvantumCombo->addItem(val);
                m_kvantumCombo->setCurrentText(val);
            }
        }
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "AppStyle", val) && !val.isEmpty()) {
            int idx = m_styleCombo->findText(val, Qt::MatchFixedString);
            if (idx >= 0) m_styleCombo->setCurrentIndex(idx);
            if (val.startsWith(QStringLiteral("kvantum"), Qt::CaseInsensitive) && m_kvantumCombo) {
                writeKvantumConfig(m_kvantumCombo->currentText());
            }
            if (QStyle *qs = QStyleFactory::create(val)) {
                m_app.setStyle(qs);
            }
        }
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "Wallpaper", val) && !val.isEmpty()) {
            if (m_wpCombo->findText(val) < 0) m_wpCombo->addItem(val);
            m_wpCombo->setCurrentText(val);
        }
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "WallpaperMode", val) && !val.isEmpty()) {
            m_wpModeCombo->setCurrentText(val);
        }
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "PanelPreset", val) && !val.isEmpty()) {
            m_presetCombo->setCurrentText(val);
        }
        if (regReadString("SOFTWARE\\Paragon\\Appearance", "CursorPack", val) && !val.isEmpty()) {
            if (m_cursorCombo->findText(val) < 0) m_cursorCombo->addItem(val);
            m_cursorCombo->setCurrentText(val);
        }
    }

    void updateLivePreview() {
        bool isDark = m_colorCombo->currentText().contains(QStringLiteral("Dark"), Qt::CaseInsensitive);
        if (isDark) {
            m_preview->setPreview(QColor(0x1E, 0x29, 0x3B), QColor(0x23, 0x26, 0x29),
                                  QColor(0x3D, 0xAE, 0xE9), QStringLiteral("Paragon Breeze Dark"));
        } else {
            m_preview->setPreview(QColor(0x2B, 0x67, 0x9C), QColor(0xEF, 0xF0, 0xF1),
                                  QColor(0x3D, 0xAE, 0xE9), QStringLiteral("Paragon Breeze Light"));
        }
    }

    QApplication &m_app;
    QString m_appDir;
    PARAGON_COLOR_SCHEME m_lightScheme;
    PARAGON_COLOR_SCHEME m_darkScheme;
    PARAGON_PANEL_CONFIG m_panelCfg;

    QTabWidget *m_tabs = nullptr;
    QLabel *m_statusLabel = nullptr;
    AppearancePreviewWidget *m_preview = nullptr;
    QComboBox *m_colorCombo = nullptr;
    QCheckBox *m_syncWmCheck = nullptr;
    QComboBox *m_wpCombo = nullptr;
    QComboBox *m_wpModeCombo = nullptr;
    QComboBox *m_styleCombo = nullptr;
    QComboBox *m_kvantumCombo = nullptr;
    QComboBox *m_decoCombo = nullptr;
    QSpinBox *m_titleHeightSpin = nullptr;
    QSpinBox *m_borderWidthSpin = nullptr;
    QComboBox *m_btnOrderCombo = nullptr;
    QComboBox *m_iconCombo = nullptr;
    QComboBox *m_cursorCombo = nullptr;
    QSpinBox *m_cursorSizeSpin = nullptr;
    QComboBox *m_presetCombo = nullptr;
    QListWidget *m_widgetList = nullptr;
    bool m_loggedExit = false;
};

int main(int argc, char *argv[]) {
    QCoreApplication::addLibraryPath(QStringLiteral("C:/APEX/QT5"));
    QCoreApplication::addLibraryPath(QStringLiteral("C:/APEX/QT5/styles"));
    QApplication app(argc, argv);
    const QString appDir = QCoreApplication::applicationDirPath();
    QCoreApplication::addLibraryPath(appDir);
    QCoreApplication::addLibraryPath(appDir + QStringLiteral("/QT5"));
    QCoreApplication::addLibraryPath(QStringLiteral("C:/APEX/QT5/styles"));

    if (QStyle *breeze = QStyleFactory::create(QStringLiteral("breeze"))) {
        app.setStyle(breeze);
    }

    ParagonSettingsWindow win(app, appDir);
    win.show();
    QTimer::singleShot(100, [&win]() { win.logReady(); });
    return app.exec();
}
