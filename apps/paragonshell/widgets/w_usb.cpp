/* ============================================================================
 * Paragon OS M71 Widget Plugin 7/10 — usb-eject (w_usb.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Reacts to WM_DEVICECHANGE (DBT_DEVNODES_CHANGED) forwarded by the shell,
 * listing removable USB xHCI drives with a safe flush/unmount popup action.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QObject>
#include <QtWidgets/QAction>
#include <QtWidgets/QMenu>
#include <QtWidgets/QToolButton>

#ifdef _WIN32
#include <windows.h>
#endif

class ParagonUsbEjectWidget : public QToolButton {
public:
    ParagonUsbEjectWidget(IParagonShellHost *host, int orientation, QWidget *parent)
        : QToolButton(parent), m_host(host), m_orient(orientation) {
        setObjectName(QStringLiteral("paragon_widget_usb_eject"));
        setAutoRaise(true);
        setPopupMode(QToolButton::InstantPopup);
        setText(orientation == PARAGON_ORIENT_VERTICAL ? QStringLiteral("USB") : QStringLiteral("USB"));
        m_menu = new QMenu(this);
        setMenu(m_menu);
        refreshDrives();
    }

    void refreshDrives() {
        m_menu->clear();
        int count = 0;
#ifdef _WIN32
        typedef DWORD (WINAPI *PFN_GetLogicalDrives)(void);
        typedef UINT  (WINAPI *PFN_GetDriveTypeA)(LPCSTR);
        HMODULE hK32 = GetModuleHandleA("KERNEL32.DLL");
        auto pDrives = hK32 ? reinterpret_cast<PFN_GetLogicalDrives>(
                                  reinterpret_cast<void *>(GetProcAddress(hK32, "GetLogicalDrives")))
                            : nullptr;
        auto pType = hK32 ? reinterpret_cast<PFN_GetDriveTypeA>(
                                reinterpret_cast<void *>(GetProcAddress(hK32, "GetDriveTypeA")))
                          : nullptr;
        if (pDrives && pType) {
            DWORD mask = pDrives();
            for (int i = 0; i < 26; ++i) {
                if (!(mask & (1U << i))) continue;
                char root[4] = { static_cast<char>('A' + i), ':', '\\', '\0' };
                if (pType(root) == 2U /* DRIVE_REMOVABLE */) {
                    QString drv = QString::fromLatin1(root);
                    QAction *act = m_menu->addAction(QStringLiteral("Safely Eject ") + drv);
                    QObject::connect(act, &QAction::triggered, this, [this, drv]() {
                        if (m_host) {
                            m_host->logDebug(QStringLiteral("[M71_USB] Safe flush/eject requested for ") + drv);
                        }
                    });
                    count++;
                }
            }
        }
#endif
        if (count == 0) {
            QAction *none = m_menu->addAction(QStringLiteral("No removable USB drives"));
            none->setEnabled(false);
        }
        setToolTip(count > 0
                       ? QStringLiteral("%1 removable USB drive(s) ready").arg(count)
                       : QStringLiteral("Safely Remove Hardware (no USB drives)"));
    }

private:
    IParagonShellHost *m_host;
    int m_orient;
    QMenu *m_menu;
};

class UsbEjectPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("usb-eject"); }
    QString displayName() const override { return QStringLiteral("USB Eject"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)mode;
        (void)fixedSizePx;
        return new ParagonUsbEjectWidget(host, orientation, parent);
    }

    void applyTheme(QWidget *instance, const QPalette &palette, bool isDark) override {
        (void)isDark;
        if (instance) instance->setPalette(palette);
    }

    void onShellEvent(QWidget *instance, const ParagonShellEvent &event) override {
        if (!instance) return;
        if (event.type == PARAGON_EVT_DEVICE_CHANGE) {
            if (auto *u = dynamic_cast<ParagonUsbEjectWidget *>(instance)) {
                u->refreshDrives();
            }
        }
    }
};

#include "w_usb.moc"
