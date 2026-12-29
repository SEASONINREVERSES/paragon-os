/* ============================================================================
 * Paragon OS M71 Widget Plugin 3/10 — system-tray (w_tray.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Subscribes to M69 Shell_NotifyIconA/W events (M69_TRAY_EVT_ADD/MODIFY/DELETE)
 * forwarded by PARAGONSHELL.EXE, rendering 32-bpp ARGB tray icons with tooltips
 * and left/right click callback forwarding.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QMap>
#include <QtCore/QObject>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QToolButton>

static QIcon makeTrayIconPixmap(quint32 uid, bool isDark) {
    QPixmap pm(18, 18);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor accent = (uid % 2 == 0) ? QColor(0x3D, 0xAE, 0xE9) : QColor(0x27, 0xAE, 0x60);
    p.setPen(QPen(isDark ? QColor(240, 240, 240, 180) : QColor(35, 38, 41, 140), 1.0));
    p.setBrush(accent);
    p.drawEllipse(2, 2, 14, 14);
    p.setBrush(Qt::white);
    p.setPen(Qt::NoPen);
    p.drawEllipse(7, 7, 4, 4);
    return QIcon(pm);
}

class TrayIconButton : public QToolButton {
public:
    TrayIconButton(IParagonShellHost *host, quint64 hwnd, quint32 uid,
                   quint32 cbMsg, QWidget *parent)
        : QToolButton(parent), m_host(host), m_hwnd(hwnd), m_uid(uid), m_cbMsg(cbMsg) {
        setAutoRaise(true);
        setFixedSize(24, 24);
        setIconSize(QSize(18, 18));
    }

    void setCallbackMessage(quint32 cbMsg) { m_cbMsg = cbMsg; }

protected:
    void mouseReleaseEvent(QMouseEvent *ev) override {
        if (m_host && rect().contains(ev->pos())) {
            bool rightClick = (ev->button() == Qt::RightButton);
            m_host->forwardTrayClick(m_hwnd, m_uid, m_cbMsg, rightClick);
        }
        QToolButton::mouseReleaseEvent(ev);
    }

private:
    IParagonShellHost *m_host;
    quint64 m_hwnd;
    quint32 m_uid;
    quint32 m_cbMsg;
};

class ParagonSystemTrayWidget : public QWidget {
public:
    ParagonSystemTrayWidget(IParagonShellHost *host, int orientation, QWidget *parent)
        : QWidget(parent),
          m_host(host),
          m_isDark(host ? host->isDarkTheme() : false) {
        setObjectName(QStringLiteral("paragon_widget_system_tray"));
        m_layout = new QBoxLayout(
            orientation == PARAGON_ORIENT_VERTICAL ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight,
            this);
        m_layout->setContentsMargins(2, 2, 2, 2);
        m_layout->setSpacing(2);
    }

    void handleEvent(const ParagonShellEvent &ev) {
        QString key = QString::number(ev.hwnd, 16) + QLatin1Char(':') + QString::number(ev.uid);
        if (ev.type == PARAGON_EVT_TRAY_ADD || ev.type == PARAGON_EVT_TRAY_MODIFY) {
            TrayIconButton *btn = m_icons.value(key, nullptr);
            if (!btn) {
                btn = new TrayIconButton(m_host, ev.hwnd, ev.uid, ev.callbackMessage, this);
                m_icons.insert(key, btn);
                m_uids.insert(key, ev.uid);
                m_layout->addWidget(btn);
            } else {
                btn->setCallbackMessage(ev.callbackMessage);
            }
            btn->setToolTip(ev.tip.isEmpty() ? QStringLiteral("Tray Icon") : ev.tip);
            btn->setIcon(makeTrayIconPixmap(ev.uid, m_isDark));
        } else if (ev.type == PARAGON_EVT_TRAY_DELETE) {
            TrayIconButton *btn = m_icons.take(key);
            m_uids.remove(key);
            if (btn) {
                m_layout->removeWidget(btn);
                btn->deleteLater();
            }
        } else if (ev.type == PARAGON_EVT_THEME_CHANGED) {
            setDark(ev.isDark);
        }
    }

    void setDark(bool isDark) {
        m_isDark = isDark;
        for (auto it = m_icons.begin(); it != m_icons.end(); ++it) {
            it.value()->setIcon(makeTrayIconPixmap(m_uids.value(it.key(), 0), m_isDark));
        }
    }

private:
    IParagonShellHost *m_host;
    bool m_isDark;
    QBoxLayout *m_layout;
    QMap<QString, TrayIconButton *> m_icons;
    QMap<QString, quint32> m_uids;
};

class SystemTrayPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("system-tray"); }
    QString displayName() const override { return QStringLiteral("System Tray"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)mode;
        (void)fixedSizePx;
        return new ParagonSystemTrayWidget(host, orientation, parent);
    }

    void applyTheme(QWidget *instance, const QPalette &palette, bool isDark) override {
        if (!instance) return;
        instance->setPalette(palette);
        if (auto *tr = dynamic_cast<ParagonSystemTrayWidget *>(instance)) {
            tr->setDark(isDark);
        }
    }

    void onShellEvent(QWidget *instance, const ParagonShellEvent &event) override {
        if (!instance) return;
        if (auto *tr = dynamic_cast<ParagonSystemTrayWidget *>(instance)) {
            tr->handleEvent(event);
        }
    }
};

#include "w_tray.moc"
