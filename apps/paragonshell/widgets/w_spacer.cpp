/* ============================================================================
 * Paragon OS M71 Widget Plugin 10/10 — spacer (w_spacer.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Expanding or fixed layout spacer for modular panel alignment.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QObject>
#include <QtWidgets/QSizePolicy>

class SpacerPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("spacer"); }
    QString displayName() const override { return QStringLiteral("Panel Spacer"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)host;
        auto *w = new QWidget(parent);
        w->setObjectName(QStringLiteral("paragon_widget_spacer"));
        w->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        if (mode == QStringLiteral("fixed") && fixedSizePx > 0) {
            if (orientation == PARAGON_ORIENT_VERTICAL) {
                w->setFixedHeight(fixedSizePx);
            } else {
                w->setFixedWidth(fixedSizePx);
            }
            w->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        } else {
            if (orientation == PARAGON_ORIENT_VERTICAL) {
                w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
            } else {
                w->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
            }
        }
        return w;
    }

    void applyTheme(QWidget *instance, const QPalette &palette, bool isDark) override {
        (void)instance;
        (void)palette;
        (void)isDark;
    }

    void onShellEvent(QWidget *instance, const ParagonShellEvent &event) override {
        (void)instance;
        (void)event;
    }
};

#include "w_spacer.moc"
