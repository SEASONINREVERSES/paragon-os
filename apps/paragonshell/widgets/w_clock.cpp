/* ============================================================================
 * Paragon OS M71 Widget Plugin 4/10 — clock-calendar (w_clock.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Displays live RTC time adjusted by the persisted OOBE UTC timezone offset
 * and opens a lightweight popup QCalendarWidget on click.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QDateTime>
#include <QtCore/QObject>
#include <QtCore/QTimer>
#include <QtWidgets/QCalendarWidget>
#include <QtWidgets/QToolButton>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidgetAction>
#include <QtWidgets/QMenu>

class ParagonClockWidget : public QToolButton {
public:
    ParagonClockWidget(IParagonShellHost *host, int orientation, QWidget *parent)
        : QToolButton(parent), m_host(host), m_orient(orientation) {
        setObjectName(QStringLiteral("paragon_widget_clock_calendar"));
        setAutoRaise(true);
        setPopupMode(QToolButton::InstantPopup);

        QMenu *menu = new QMenu(this);
        auto *cal = new QCalendarWidget(menu);
        cal->setGridVisible(true);
        auto *wa = new QWidgetAction(menu);
        wa->setDefaultWidget(cal);
        menu->addAction(wa);
        setMenu(menu);

        m_timer = new QTimer(this);
        QObject::connect(m_timer, &QTimer::timeout, this, [this]() { updateClock(); });
        m_timer->start(1000);
        updateClock();
    }

    void updateClock() {
        int offMin = m_host ? m_host->utcOffsetMinutes() : 0;
        QDateTime dt = QDateTime::currentDateTimeUtc().addSecs(static_cast<qint64>(offMin) * 60);
        if (m_orient == PARAGON_ORIENT_VERTICAL) {
            setText(dt.toString(QStringLiteral("HH:mm")));
        } else {
            setText(dt.toString(QStringLiteral("HH:mm")));
        }
        int hrs = offMin / 60;
        QString tz = QStringLiteral("UTC%1%2")
                         .arg(hrs >= 0 ? QStringLiteral("+") : QString())
                         .arg(hrs);
        setToolTip(dt.toString(QStringLiteral("ddd, MMM d yyyy HH:mm:ss")) + QStringLiteral(" (") + tz + QLatin1Char(')'));
    }

private:
    IParagonShellHost *m_host;
    int m_orient;
    QTimer *m_timer;
};

class ClockCalendarPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("clock-calendar"); }
    QString displayName() const override { return QStringLiteral("Clock & Calendar"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)mode;
        (void)fixedSizePx;
        return new ParagonClockWidget(host, orientation, parent);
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

#include "w_clock.moc"
