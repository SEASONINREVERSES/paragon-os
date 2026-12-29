/* ============================================================================
 * Paragon OS M71/M72 Widget Plugin 1/10 — app-launcher (w_launch.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Paragon glossy 'P' monogram button + declarative categorized app menu
 * loaded from \APEX\CONFIG\apps.json (with safe built-in fallback).
 * ============================================================================ */
#include "paragon_widget.h"
#include "paragon_apps.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QMap>
#include <QtCore/QObject>
#include <QtGui/QLinearGradient>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QAction>
#include <QtWidgets/QMenu>
#include <QtWidgets/QToolButton>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static void launcherDebugLog(const QString &msg) {
#ifdef _WIN32
    QByteArray b = (msg + QStringLiteral("\n")).toLatin1();
    OutputDebugStringA(b.constData());
#else
    (void)msg;
#endif
}

static void loadAppsRegistry(PARAGON_APP_REGISTRY *reg) {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString candidates[] = {
        QStringLiteral("C:\\APEX\\CONFIG\\apps.json"),
        QStringLiteral("\\APEX\\CONFIG\\apps.json"),
        appDir + QStringLiteral("/apps.json"),
        appDir + QStringLiteral("/CONFIG/apps.json"),
    };
    for (const QString &p : candidates) {
        if (QFile::exists(p)) {
            QByteArray pathUtf8 = p.toUtf8();
            int ok = paragon_apps_load_file(pathUtf8.constData(), reg);
            if (ok) {
                launcherDebugLog(QStringLiteral("[PARAGONSHELL] APPS_JSON=LOADED PATH=%1 COUNT=%2")
                                     .arg(p)
                                     .arg(reg->count));
            } else {
                launcherDebugLog(QStringLiteral("[PARAGONSHELL] APPS_JSON=FALLBACK_MALFORMED PATH=%1 COUNT=%2")
                                     .arg(p)
                                     .arg(reg->count));
            }
            return;
        }
    }
    paragon_apps_load_defaults(reg);
    launcherDebugLog(QStringLiteral("[PARAGONSHELL] APPS_JSON=FALLBACK_DEFAULT COUNT=%1").arg(reg->count));
}

static QIcon makeParagonMonogramIcon(bool isDark) {
    QPixmap pm(24, 24);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    QLinearGradient grad(0, 0, 0, 24);
    if (isDark) {
        grad.setColorAt(0.0, QColor(0x3D, 0xAE, 0xE9));
        grad.setColorAt(1.0, QColor(0x1D, 0x6F, 0xA5));
    } else {
        grad.setColorAt(0.0, QColor(0x47, 0xB8, 0xF0));
        grad.setColorAt(1.0, QColor(0x1E, 0x7A, 0xB8));
    }
    p.setPen(QPen(QColor(0xFF, 0xFF, 0xFF, 160), 1.0));
    p.setBrush(grad);
    p.drawRoundedRect(1, 1, 22, 22, 6, 6);

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 58));
    p.drawRoundedRect(2, 2, 20, 9, 4, 4);

    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(15);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRect(0, 0, 24, 24), Qt::AlignCenter, QStringLiteral("P"));
    return QIcon(pm);
}

class ParagonLauncherButton : public QToolButton {
public:
    ParagonLauncherButton(IParagonShellHost *host, const QString &mode,
                          int orientation, QWidget *parent)
        : QToolButton(parent), m_host(host), m_mode(mode), m_orient(orientation) {
        setObjectName(QStringLiteral("paragon_widget_app_launcher"));
        setAutoRaise(true);
        setPopupMode(QToolButton::InstantPopup);
        setToolTip(QStringLiteral("Paragon Application Launcher"));
        setIconSize(QSize(22, 22));
        if (orientation == PARAGON_ORIENT_HORIZONTAL && mode != QStringLiteral("icon")) {
            setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            setText(QStringLiteral("Paragon"));
        } else {
            setToolButtonStyle(Qt::ToolButtonIconOnly);
        }
        buildMenu();
        updateTheme(host ? host->isDarkTheme() : false);
    }

    void updateTheme(bool isDark) {
        setIcon(makeParagonMonogramIcon(isDark));
    }

private:
    void addLaunchAction(QMenu *menu, const QString &label, const QString &exe) {
        QAction *act = menu->addAction(label);
        QObject::connect(act, &QAction::triggered, this, [this, exe]() {
            if (m_host) m_host->launchApp(exe);
        });
    }

    void buildMenu() {
        QMenu *menu = new QMenu(this);
        menu->setObjectName(QStringLiteral("paragon_launcher_menu"));

        PARAGON_APP_REGISTRY reg;
        loadAppsRegistry(&reg);

        QMap<QString, QMenu *> catMenus;
        QStringList catOrder;
        for (uint32_t i = 0; i < reg.count; ++i) {
            const PARAGON_APP_ENTRY &e = reg.entries[i];
            QString cat = QString::fromUtf8(e.category);
            if (cat.isEmpty()) cat = QStringLiteral("Applications");
            if (!catMenus.contains(cat)) {
                catMenus.insert(cat, menu->addMenu(cat));
                catOrder.append(cat);
            }
            addLaunchAction(catMenus.value(cat),
                            QString::fromUtf8(e.display_name),
                            QString::fromUtf8(e.exe_path));
        }

        menu->addSeparator();
        QMenu *layouts = menu->addMenu(QStringLiteral("Panel Layout"));
        const char *presets[4][2] = {
            {"Windows Traditional", "windows-traditional"},
            {"Top Bar + Floating Dock", "top-bar-dock"},
            {"GNOME 2 Split", "gnome2-split"},
            {"Unity Style", "unity-style"},
        };
        for (int i = 0; i < 4; ++i) {
            QString key = QString::fromLatin1(presets[i][1]);
            QAction *pa = layouts->addAction(QString::fromLatin1(presets[i][0]));
            QObject::connect(pa, &QAction::triggered, this, [this, key]() {
                if (m_host) m_host->switchPreset(key);
            });
        }

        menu->addSeparator();
        QAction *aReboot = menu->addAction(QStringLiteral("Reboot"));
        QObject::connect(aReboot, &QAction::triggered, this, [this]() {
            if (m_host) m_host->requestPowerAction(QStringLiteral("reboot"));
        });
        QAction *aShut = menu->addAction(QStringLiteral("Shutdown"));
        QObject::connect(aShut, &QAction::triggered, this, [this]() {
            if (m_host) m_host->requestPowerAction(QStringLiteral("shutdown"));
        });

        setMenu(menu);
    }

    IParagonShellHost *m_host;
    QString m_mode;
    int m_orient;
};

class AppLauncherPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("app-launcher"); }
    QString displayName() const override { return QStringLiteral("Application Launcher"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)fixedSizePx;
        return new ParagonLauncherButton(host, mode, orientation, parent);
    }

    void applyTheme(QWidget *instance, const QPalette &palette, bool isDark) override {
        if (!instance) return;
        instance->setPalette(palette);
        if (auto *btn = dynamic_cast<ParagonLauncherButton *>(instance)) {
            btn->updateTheme(isDark);
        }
    }

    void onShellEvent(QWidget *instance, const ParagonShellEvent &event) override {
        if (!instance) return;
        if (event.type == PARAGON_EVT_THEME_CHANGED) {
            if (auto *btn = dynamic_cast<ParagonLauncherButton *>(instance)) {
                btn->updateTheme(event.isDark);
            }
        }
    }
};

#include "w_launch.moc"
