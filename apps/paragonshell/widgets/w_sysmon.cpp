/* ============================================================================
 * Paragon OS M71 Widget Plugin 5/10 — sysmon (w_sysmon.dll)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Compact CPU/RAM telemetry indicator polling kernel sys_sysmon.c
 * (SYSCALL64_SYSMON_SNAPSHOT = 0x2020U) at 1 Hz; clicking opens PRGNMON.EXE
 * or APEXTMGR.EXE.
 * ============================================================================ */
#include "paragon_widget.h"

#include <QtCore/QObject>
#include <QtCore/QTimer>
#include <QtWidgets/QToolButton>
#include <cstdint>

#define SYSCALL64_SYSMON_SNAPSHOT 0x2020ULL

struct ParagonSysmonSnapshot {
    uint64_t UptimeTicks;
    uint64_t TotalRamBytes;
    uint64_t ActivePfnPages;
    uint64_t PoolTotalBytes;
    uint64_t PoolUsedBytes;
    uint64_t PoolFreeBytes;
    uint32_t ActivePoolAllocs;
    uint32_t ProcessCount;
    uint32_t ThreadCount;
    uint32_t ShellExecCount;
};

static inline uint64_t paragonSysmonCall(ParagonSysmonSnapshot *snap) {
#if defined(__x86_64__)
    uint64_t ret = 0xFFFFFFFFULL;
    register uint64_t r10 __asm__("r10") = reinterpret_cast<uint64_t>(snap);
    register uint64_t rdx __asm__("rdx") = 0ULL;
    register uint64_t r8  __asm__("r8")  = 0ULL;
    __asm__ __volatile__ (
        "syscall"
        : "=a"(ret)
        : "a"(SYSCALL64_SYSMON_SNAPSHOT), "r"(r10), "r"(rdx), "r"(r8)
        : "rcx", "r11", "memory"
    );
    return ret;
#else
    (void)snap;
    return 0xFFFFFFFFULL;
#endif
}

class ParagonSysmonWidget : public QToolButton {
public:
    ParagonSysmonWidget(IParagonShellHost *host, int orientation, QWidget *parent)
        : QToolButton(parent), m_host(host), m_orient(orientation) {
        setObjectName(QStringLiteral("paragon_widget_sysmon"));
        setAutoRaise(true);
        setText(orientation == PARAGON_ORIENT_VERTICAL ? QStringLiteral("SYS") : QStringLiteral("MEM --%"));
        setToolTip(QStringLiteral("System Monitor (click for PRGNMON / APEXTMGR)"));

        QObject::connect(this, &QToolButton::clicked, this, [this]() {
            if (!m_host) return;
            if (!m_host->launchApp(QStringLiteral("\\APEX\\PRGNMON.EXE"))) {
                m_host->launchApp(QStringLiteral("\\APEX\\APEXTMGR.EXE"));
            }
        });

        m_timer = new QTimer(this);
        QObject::connect(m_timer, &QTimer::timeout, this, [this]() { sample(); });
        m_timer->start(1000);
        sample();
    }

    void sample() {
        ParagonSysmonSnapshot snap = {};
        if (paragonSysmonCall(&snap) == 0ULL && snap.TotalRamBytes > 0ULL) {
            uint64_t usedBytes = snap.ActivePfnPages * 4096ULL;
            uint64_t pct = (usedBytes * 100ULL) / snap.TotalRamBytes;
            if (pct > 100ULL) pct = 100ULL;
            if (m_orient == PARAGON_ORIENT_VERTICAL) {
                setText(QStringLiteral("%1%").arg(pct));
            } else {
                setText(QStringLiteral("P:%1 RAM:%2%").arg(snap.ProcessCount).arg(pct));
            }
            setToolTip(QStringLiteral("Processes: %1 | Threads: %2 | Pool: %3/%4 KB")
                           .arg(snap.ProcessCount)
                           .arg(snap.ThreadCount)
                           .arg(snap.PoolUsedBytes / 1024ULL)
                           .arg(snap.PoolTotalBytes / 1024ULL));
        }
    }

private:
    IParagonShellHost *m_host;
    int m_orient;
    QTimer *m_timer;
};

class SysmonPlugin : public QObject, public IParagonWidget {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID PARAGON_WIDGET_IID)
    Q_INTERFACES(IParagonWidget)

public:
    QString widgetId() const override { return QStringLiteral("sysmon"); }
    QString displayName() const override { return QStringLiteral("System Monitor"); }
    int orientationSupported() const override { return PARAGON_ORIENT_BOTH; }

    QWidget *createWidget(QWidget *parent, IParagonShellHost *host,
                          const QString &mode, int orientation, int fixedSizePx) override {
        (void)mode;
        (void)fixedSizePx;
        return new ParagonSysmonWidget(host, orientation, parent);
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

#include "w_sysmon.moc"
