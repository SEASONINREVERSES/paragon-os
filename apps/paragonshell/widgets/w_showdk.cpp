/* ============================================================================
 * Paragon OS M71 Widget Plugin 9/10 — show-desktop (w_showdk.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Minimizes or restores all normal top-level windows cleanly.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QObject>
#include <QtWidgets/QToolButton>

class ParagonShowDesktopWidget : public QToolButton {
public:
    ParagonShowDesktopWidget(IParagonShellHost *host, int orientation, QWidget *parent)
        : QToolButton(parent), m_host(host) {
        setObjectName(QStringLiteral("paragon_widget_show_desktop"));
        setAutoRaise(true);
        setToolTip(QStringLiteral("Show Desktop (Minimize / Restore Windows)"));
        if (orientation == PARAGON_ORIENT_VERTICAL) {
            setFixedHeight(14);
        } else {
            setFixedWidth(14);
        }
        QObject::connect(this, &QToolButton::clicked, this, [this]() {
            if (m_host) m_host->toggleShowDesktop();
        });
    }

private:
    IParagonShellHost *m_host;
};

class ShowDesktopPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("show-desktop"); }
    QString displayName() const override { return QStringLiteral("Show Desktop"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)mode;
        (void)fixedSizePx;
        return new ParagonShowDesktopWidget(host, orientation, parent);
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

#include "w_showdk.moc"
