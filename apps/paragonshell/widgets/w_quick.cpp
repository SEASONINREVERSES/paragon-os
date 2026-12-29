/* ============================================================================
 * Paragon OS M71/M72 Widget Plugin 8/10 — quick-launch (w_quick.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Declarative pinned app launcher strip loaded from \APEX\CONFIG\apps.json
 * (pinned == true entries) with built-in fallback.
 * ============================================================================ */
#include "paragon_widget.h"
#include "paragon_apps.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QObject>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QToolButton>

static void loadQuickApps(PARAGON_APP_REGISTRY *reg) {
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
            (void)paragon_apps_load_file(pathUtf8.constData(), reg);
            return;
        }
    }
    paragon_apps_load_defaults(reg);
}

static QIcon makeQuickBadge(const QString &tag, const QColor &accent) {
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawRoundedRect(1, 1, 18, 18, 4, 4);
    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(10);
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRect(0, 0, 20, 20), Qt::AlignCenter, tag);
    return QIcon(pm);
}

class ParagonQuickLaunchWidget : public QWidget {
public:
    ParagonQuickLaunchWidget(IParagonShellHost *host, int orientation, QWidget *parent)
        : QWidget(parent), m_host(host) {
        setObjectName(QStringLiteral("paragon_widget_quick_launch"));
        auto *lay = new QBoxLayout(
            orientation == PARAGON_ORIENT_VERTICAL ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight,
            this);
        lay->setContentsMargins(2, 2, 2, 2);
        lay->setSpacing(2);

        PARAGON_APP_REGISTRY reg;
        loadQuickApps(&reg);

        int added = 0;
        for (uint32_t i = 0; i < reg.count && added < 8; ++i) {
            const PARAGON_APP_ENTRY &e = reg.entries[i];
            if (!e.pinned) continue;
            auto *btn = new QToolButton(this);
            btn->setAutoRaise(true);
            btn->setFixedSize(26, 26);
            btn->setIconSize(QSize(18, 18));
            btn->setIcon(makeQuickBadge(QString::fromUtf8(e.badge),
                                        QColor::fromRgb(e.accent_rgb)));
            btn->setToolTip(QString::fromUtf8(e.display_name));
            QString exe = QString::fromUtf8(e.exe_path);
            QObject::connect(btn, &QToolButton::clicked, this, [this, exe]() {
                if (m_host) m_host->launchApp(exe);
            });
            lay->addWidget(btn);
            added++;
        }
    }

private:
    IParagonShellHost *m_host;
};

class QuickLaunchPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("quick-launch"); }
    QString displayName() const override { return QStringLiteral("Quick Launch"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)mode;
        (void)fixedSizePx;
        return new ParagonQuickLaunchWidget(host, orientation, parent);
    }

    void applyTheme(QWidget *instance, const QPalette &palette, bool isDark) override {
        (void)isDark;
        if (instance) instance->setPalette(palette);
    }

    void onShellEvent(QWidget *instance, const ParagonShellEvent &event) override {
        (void)instance;
        (void)event;
    }
};

#include "w_quick.moc"
