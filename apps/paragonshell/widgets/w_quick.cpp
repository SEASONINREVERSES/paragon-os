/* ============================================================================
 * Paragon OS M71 Widget Plugin 8/10 — quick-launch (w_quick.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Configurable pinned app launcher strip (Explorer, Browser, Terminal, Settings).
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QObject>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QToolButton>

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

        struct PinItem { const char *tag; const char *tip; const char *exe; uint32_t rgb; };
        const PinItem pins[] = {
            {"F",  "File Explorer (APEXEXP.EXE)",  "\\APEX\\APEXEXP.EXE",    0x2980B9U},
            {"W",  "Web Browser (APEXWEB.EXE)",    "\\APEX\\APEXWEB.EXE",    0x16A085U},
            {">_", "Command Prompt (CMD.EXE)",     "\\APEX\\CMD.EXE",        0x34495EU},
            {"S",  "Settings (PARAGONSET.EXE)",    "\\APEX\\PARAGONSET.EXE", 0x8E44ADU},
        };
        for (const auto &pin : pins) {
            auto *btn = new QToolButton(this);
            btn->setAutoRaise(true);
            btn->setFixedSize(26, 26);
            btn->setIconSize(QSize(18, 18));
            btn->setIcon(makeQuickBadge(QString::fromLatin1(pin.tag), QColor::fromRgb(pin.rgb)));
            btn->setToolTip(QString::fromLatin1(pin.tip));
            QString exe = QString::fromLatin1(pin.exe);
            QObject::connect(btn, &QToolButton::clicked, this, [this, exe]() {
                if (m_host) m_host->launchApp(exe);
            });
            lay->addWidget(btn);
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
