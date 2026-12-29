/* ============================================================================
 * Paragon OS M71 Widget Plugin 6/10 — net-status (w_net.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Non-blocking IPHLPAPI.DLL online/offline indicator (zero hang under -nic none).
 * Resolves GetAdaptersInfo dynamically so static PE closure never fails.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QObject>
#include <QtCore/QTimer>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QToolButton>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {
struct ParagonIpAddrString {
    ParagonIpAddrString *Next;
    char IpAddress[16];
    char IpMask[16];
    uint32_t Context;
};

struct ParagonIpAdapterInfo {
    ParagonIpAdapterInfo *Next;
    uint32_t ComboIndex;
    char AdapterName[260];
    char Description[132];
    uint32_t AddressLength;
    uint8_t Address[8];
    uint32_t Index;
    uint32_t Type;
    uint32_t DhcpEnabled;
    ParagonIpAddrString *CurrentIpAddress;
    ParagonIpAddrString IpAddressList;
    ParagonIpAddrString GatewayList;
    ParagonIpAddrString DhcpServer;
    int HaveWins;
    ParagonIpAddrString PrimaryWinsServer;
    ParagonIpAddrString SecondaryWinsServer;
    int64_t LeaseObtained;
    int64_t LeaseExpires;
};

typedef uint32_t (__stdcall *PFN_GetAdaptersInfo)(ParagonIpAdapterInfo *, uint32_t *);
} // namespace

static QIcon makeNetStatusIcon(bool online) {
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(online ? QColor(0x27, 0xAE, 0x60) : QColor(0x95, 0xA5, 0xA6));
    p.drawEllipse(3, 3, 10, 10);
    return QIcon(pm);
}

class ParagonNetStatusWidget : public QToolButton {
public:
    ParagonNetStatusWidget(int orientation, QWidget *parent)
        : QToolButton(parent), m_orient(orientation) {
        setObjectName(QStringLiteral("paragon_widget_net_status"));
        setAutoRaise(true);
        setIconSize(QSize(16, 16));
        setToolButtonStyle(orientation == PARAGON_ORIENT_VERTICAL
                               ? Qt::ToolButtonIconOnly
                               : Qt::ToolButtonTextBesideIcon);

        m_timer = new QTimer(this);
        QObject::connect(m_timer, &QTimer::timeout, this, [this]() { pollNetwork(); });
        m_timer->start(5000);
        pollNetwork();
    }

    void pollNetwork() {
        bool online = false;
        QString ipText = QStringLiteral("Offline");
#ifdef _WIN32
        static HMODULE s_iphlp = nullptr;
        static PFN_GetAdaptersInfo s_fn = nullptr;
        static bool s_tried = false;
        if (!s_tried) {
            s_tried = true;
            s_iphlp = LoadLibraryA("IPHLPAPI.DLL");
            if (s_iphlp) {
                s_fn = reinterpret_cast<PFN_GetAdaptersInfo>(
                    reinterpret_cast<void *>(GetProcAddress(s_iphlp, "GetAdaptersInfo")));
            }
        }
        if (s_fn) {
            ParagonIpAdapterInfo info;
            std::memset(&info, 0, sizeof(info));
            uint32_t sz = static_cast<uint32_t>(sizeof(info));
            if (s_fn(&info, &sz) == 0U && info.IpAddressList.IpAddress[0] != '\0' &&
                std::strcmp(info.IpAddressList.IpAddress, "0.0.0.0") != 0) {
                online = true;
                ipText = QString::fromLatin1(info.IpAddressList.IpAddress);
            }
        }
#endif
        setIcon(makeNetStatusIcon(online));
        if (m_orient != PARAGON_ORIENT_VERTICAL) {
            setText(online ? QStringLiteral("NET") : QStringLiteral("OFF"));
        }
        setToolTip(online ? (QStringLiteral("Network Online: ") + ipText)
                          : QStringLiteral("Network Offline (no NIC)"));
    }

private:
    int m_orient;
    QTimer *m_timer;
};

class NetStatusPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("net-status"); }
    QString displayName() const override { return QStringLiteral("Network Status"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)host;
        (void)mode;
        (void)fixedSizePx;
        return new ParagonNetStatusWidget(orientation, parent);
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

#include "w_net.moc"
