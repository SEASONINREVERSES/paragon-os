/* ============================================================================
 * Paragon OS M71 Widget Plugin 2/10 — taskbar (w_taskbr.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Classic labeled window buttons or icon-only dock mode (horizontal/vertical).
 * Driven purely by shell events (HSHELL_WINDOWCREATED/DESTROYED/ACTIVATED/REDRAW)
 * forwarded by PARAGONSHELL.EXE — zero polling timers.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QMap>
#include <QtCore/QObject>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QBoxLayout>
#include <QtWidgets/QToolButton>

static QIcon makeWindowBadgeIcon(const QString &title, bool active, bool isDark) {
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor bg = active ? QColor(0x3D, 0xAE, 0xE9)
                       : (isDark ? QColor(0x4D, 0x52, 0x57) : QColor(0xC9, 0xCE, 0xD3));
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(1, 1, 18, 18, 4, 4);

    QString ch = title.isEmpty() ? QStringLiteral("W") : title.left(1).toUpper();
    QFont f = p.font();
    f.setBold(true);
    f.setPixelSize(11);
    p.setFont(f);
    p.setPen(active || isDark ? Qt::white : QColor(0x23, 0x26, 0x29));
    p.drawText(QRect(0, 0, 20, 20), Qt::AlignCenter, ch);
    return QIcon(pm);
}

class ParagonTaskbarWidget : public QWidget {
public:
    ParagonTaskbarWidget(IParagonShellHost *host, const QString &mode,
                         int orientation, QWidget *parent)
        : QWidget(parent),
          m_host(host),
          m_iconOnly(mode == QStringLiteral("icon") || orientation == PARAGON_ORIENT_VERTICAL),
          m_orient(orientation),
          m_activeHwnd(0),
          m_isDark(host ? host->isDarkTheme() : false) {
        setObjectName(QStringLiteral("paragon_widget_taskbar"));
        m_layout = new QBoxLayout(
            orientation == PARAGON_ORIENT_VERTICAL ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight,
            this);
        m_layout->setContentsMargins(2, 2, 2, 2);
        m_layout->setSpacing(3);
        m_layout->addStretch(1);
    }

    void handleEvent(const ParagonShellEvent &ev) {
        if (ev.type == PARAGON_EVT_WINDOW_CREATED) {
            upsertWindow(ev.hwnd, ev.title);
        } else if (ev.type == PARAGON_EVT_WINDOW_DESTROYED) {
            removeWindow(ev.hwnd);
        } else if (ev.type == PARAGON_EVT_WINDOW_ACTIVATED) {
            m_activeHwnd = ev.hwnd;
            if (ev.hwnd != 0 && !m_buttons.contains(ev.hwnd) && !ev.title.isEmpty()) {
                upsertWindow(ev.hwnd, ev.title);
            }
            refreshStyles();
        } else if (ev.type == PARAGON_EVT_WINDOW_REDRAW) {
            if (ev.hwnd != 0 && m_buttons.contains(ev.hwnd) && !ev.title.isEmpty()) {
                m_titles[ev.hwnd] = ev.title;
                updateButtonVisual(ev.hwnd);
            }
        } else if (ev.type == PARAGON_EVT_THEME_CHANGED) {
            m_isDark = ev.isDark;
            refreshStyles();
        }
    }

    void setDark(bool isDark) {
        m_isDark = isDark;
        refreshStyles();
    }

private:
    void upsertWindow(quint64 hwnd, const QString &title) {
        if (hwnd == 0) return;
        QString label = title.isEmpty() ? QStringLiteral("Window") : title;
        m_titles[hwnd] = label;
        if (m_buttons.contains(hwnd)) {
            updateButtonVisual(hwnd);
            return;
        }
        auto *btn = new QToolButton(this);
        btn->setAutoRaise(true);
        btn->setCheckable(true);
        btn->setIconSize(QSize(18, 18));
        if (m_iconOnly) {
            btn->setToolButtonStyle(Qt::ToolButtonIconOnly);
            btn->setFixedSize(32, 32);
        } else {
            btn->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            btn->setMinimumWidth(84);
            btn->setMaximumWidth(160);
        }
        QObject::connect(btn, &QToolButton::clicked, this, [this, hwnd]() {
            if (m_host) m_host->activateWindow(hwnd);
        });
        int insertIdx = m_layout->count() > 0 ? m_layout->count() - 1 : 0;
        m_layout->insertWidget(insertIdx, btn);
        m_buttons[hwnd] = btn;
        updateButtonVisual(hwnd);
    }

    void removeWindow(quint64 hwnd) {
        auto it = m_buttons.find(hwnd);
        if (it == m_buttons.end()) return;
        QToolButton *btn = it.value();
        m_buttons.erase(it);
        m_titles.remove(hwnd);
        m_layout->removeWidget(btn);
        btn->deleteLater();
        if (m_activeHwnd == hwnd) m_activeHwnd = 0;
    }

    void updateButtonVisual(quint64 hwnd) {
        auto it = m_buttons.find(hwnd);
        if (it == m_buttons.end()) return;
        QToolButton *btn = it.value();
        QString title = m_titles.value(hwnd, QStringLiteral("Window"));
        bool active = (hwnd == m_activeHwnd);
        btn->setChecked(active);
        btn->setToolTip(title);
        btn->setIcon(makeWindowBadgeIcon(title, active, m_isDark));
        if (!m_iconOnly) {
            QString clipped = title.size() > 16 ? (title.left(15) + QStringLiteral("...")) : title;
            btn->setText(clipped);
        }
    }

    void refreshStyles() {
        for (auto it = m_buttons.begin(); it != m_buttons.end(); ++it) {
            updateButtonVisual(it.key());
        }
    }

    IParagonShellHost *m_host;
    bool m_iconOnly;
    int m_orient;
    quint64 m_activeHwnd;
    bool m_isDark;
    QBoxLayout *m_layout;
    QMap<quint64, QToolButton *> m_buttons;
    QMap<quint64, QString> m_titles;
};

class TaskbarPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("taskbar"); }
    QString displayName() const override { return QStringLiteral("Taskbar"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)fixedSizePx;
        return new ParagonTaskbarWidget(host, mode, orientation, parent);
    }

    void applyTheme(QWidget *instance, const QPalette &palette, bool isDark) override {
        if (!instance) return;
        instance->setPalette(palette);
        if (auto *tb = dynamic_cast<ParagonTaskbarWidget *>(instance)) {
            tb->setDark(isDark);
        }
    }

    void onShellEvent(QWidget *instance, const ParagonShellEvent &event) override {
        if (!instance) return;
        if (auto *tb = dynamic_cast<ParagonTaskbarWidget *>(instance)) {
            tb->handleEvent(event);
        }
    }
};

#include "w_taskbr.moc"
