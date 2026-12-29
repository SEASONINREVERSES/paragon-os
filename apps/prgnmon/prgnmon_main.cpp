/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Split-Pane Qt Telemetry Terminal (PRGNMON.EXE)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT Qt 5.15.2 + Breeze live telemetry dashboard built over the locked
 * v0.5.3.1 Ring 0 ABI (zero kernel ABI breakage):
 *   - Main Log Terminal Pane: full seq_id=0 replay ([BOOT64]..[WINLOGON]),
 *     live tail, delta-ms column, color-coded severity badges, Pause/Resume,
 *     subsystem tag filter chips, text search, and Export Log... to FAT32.
 *   - Pinned Live Telemetry Strip (2 Hz): Commit Charge/Limit, 4-state PFN
 *     (Zeroed/Free/Active/Standby), top 4-byte ASCII Kernel Pool Tags,
 *     RDTSC User/Kernel/IRQ/DPC %, Shadow GDI handle table count, and
 *     WINLOGON shell restart counters.
 * ============================================================================ */
#include <QtCore/QCoreApplication>
#include <QtCore/QFile>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QKeyEvent>
#include <QtWidgets/QApplication>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGroupBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStyleFactory>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <cstdint>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* Locked Paragon OS amd64 Ring 3 telemetry syscalls */
static constexpr uint64_t SYSCALL64_SYSMON_SNAPSHOT      = 0x2020ULL;
static constexpr uint64_t SYSCALL64_KLOG_QUERY           = 0x2026ULL;
static constexpr uint64_t SYSCALL64_SYSMON_POOL_TAGS     = 0x2028ULL;
static constexpr uint64_t SYSCALL64_MM_QUERY_STATS       = 0x2049ULL;
static constexpr uint64_t SYSCALL64_M66_QUERY_EXEC_STATS = 0x2056ULL;
static constexpr uint64_t SYSCALL64_M67_QUERY_STATS      = 0x206FULL;
static constexpr uint64_t SYSCALL64_M68_QUERY_STATS      = 0x2076ULL;

static uint64_t paragonSyscall(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) {
#if defined(_WIN32) && defined(__x86_64__)
    uint64_t ret = 0;
    register uint64_t r10 __asm__("r10") = a1;
    register uint64_t rdx __asm__("rdx") = a2;
    register uint64_t r8  __asm__("r8")  = a3;
    register uint64_t r9  __asm__("r9")  = a4;
    __asm__ __volatile__(
        "syscall"
        : "=a"(ret)
        : "a"(num), "r"(r10), "r"(rdx), "r"(r8), "r"(r9)
        : "rcx", "r11", "memory");
    return ret;
#else
    (void)num; (void)a1; (void)a2; (void)a3; (void)a4;
    return 0;
#endif
}

static void monLog(const QString &msg) {
#ifdef _WIN32
    QByteArray b = (msg + QStringLiteral("\n")).toLatin1();
    OutputDebugStringA(b.constData());
#else
    (void)msg;
#endif
}

/* Locked ABI structs (matching apex_klog.h, apex_sysmon.h, apex_mm65.h, apex_m66.h, apex_m67.h, apex_m68.h) */
struct KlogRecord {
    uint64_t seq_id;
    uint32_t boot_ms;
    uint8_t  irql;
    uint8_t  level;
    uint16_t flags;
    uint32_t pid;
    uint32_t tid;
    char     tag[12];
    char     text[192];
    uint8_t  reserved[28];
};

struct KlogQueryReq {
    uint64_t CursorSeq;
    uint32_t WaitTimeoutMs;
    uint32_t ReturnedCount;
    uint64_t NextSeq;
    uint64_t DroppedCount;
    uint64_t TotalWritten;
};

struct SysmonSnapshot {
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

struct MmPfnStats {
    uint64_t TotalPages;
    uint64_t FreePages;
    uint64_t ZeroedPages;
    uint64_t ActivePages;
    uint64_t StandbyPages;
    uint64_t AllocatedTotal;
    uint64_t FreedTotal;
    uint64_t StandbyReclaimed;
    uint64_t CommitChargePages;
    uint64_t CommitLimitPages;
    uint64_t ProcessWorkingSetPages;
    uint64_t ProcessPrivatePages;
    uint64_t DemandZeroFaults;
    uint64_t GuardPageFaults;
    uint64_t CowFaults;
    uint64_t ActiveVads;
    uint64_t ActiveSections;
};

struct M66ExecStats {
    uint64_t TotalTsc;
    uint64_t InterruptCycles;
    uint64_t DpcCycles;
    uint64_t ThreadCycles;
    uint64_t ContextSwitches;
    uint64_t PriorityBoosts;
    uint64_t PriorityDecays;
    uint64_t ActiveIocps;
    uint64_t IocpPacketsPosted;
    uint64_t IocpPacketsDequeued;
    uint64_t IocpBypassedByEventBit;
    uint64_t CancelledSyncIos;
    uint64_t IoTimerExpirations;
    uint64_t WdmActiveDevices;
    uint64_t VerifierFaultsCaught;
    uint64_t VerifierOomInjected;
    uint64_t LoaderHintHits;
    uint64_t LoaderHintMisses;
};

struct PoolTagEntry {
    uint32_t Tag;
    uint32_t ActiveAllocs;
    uint64_t ActiveBytes;
    uint64_t PeakBytes;
};

struct M67Rect { int32_t Left, Top, Right, Bottom; };
struct M67Win32kStats {
    uint32_t ActiveGdiHandles;
    uint32_t PeakGdiHandles;
    uint32_t ActiveDibs;
    uint32_t CrossProcessDenied;
    uint32_t BatchFlushes;
    uint32_t BatchedOpsExecuted;
    uint32_t ActiveWindows;
    uint32_t RegisteredShellHooks;
    uint32_t ShellEventsDelivered;
    uint32_t LayeredComposites;
    uint32_t OpaqueFastPathBlits;
    uint32_t QueueNormalDrops;
    uint32_t QueueUpPreserved;
    uint32_t HungWindowsFrosted;
    uint32_t CrossThreadAttaches;
    uint32_t DisplayChangeBroadcasts;
    uint32_t DeviceChangeBroadcasts;
    uint32_t RegNotifyWakeups;
    M67Rect  WorkArea;
    int32_t  ScreenWidth;
    int32_t  ScreenHeight;
    uint32_t CurrentControlSet;
    uint32_t LastKnownGoodSet;
};

struct M68SupervisorStats {
    uint32_t BootOk;
    uint32_t CrashCount;
    uint32_t RespawnTotal;
    uint32_t FallbackTotal;
    uint32_t CleanExitTotal;
    uint32_t LkgRollbacks;
    uint32_t SehFirstChance;
    uint32_t SehHandled;
    uint32_t SehContinueExec;
    uint32_t SehFinallyAbnormal;
    uint32_t SehSecondChance;
    uint32_t OutOfProcCrashes;
    uint32_t MinidumpsPrepared;
    uint32_t NmiDumpsTriggered;
    char     ActiveShell[128];
    char     LkgShell[128];
};

static QString levelName(uint8_t lvl) {
    switch (lvl) {
        case 0: return QStringLiteral("DBG");
        case 1: return QStringLiteral("INFO");
        case 2: return QStringLiteral("OK");
        case 3: return QStringLiteral("WARN");
        case 4: return QStringLiteral("ERR");
        default: return QStringLiteral("FATAL");
    }
}

static QColor levelColor(uint8_t lvl) {
    switch (lvl) {
        case 0: return QColor(0x94, 0xA3, 0xB8);
        case 1: return QColor(0x38, 0xBD, 0xF8);
        case 2: return QColor(0x22, 0xC5, 0x5E);
        case 3: return QColor(0xF5, 0x9E, 0x0B);
        case 4: return QColor(0xEF, 0x44, 0x44);
        default: return QColor(0xDC, 0x26, 0x26);
    }
}

static QString tagToAscii(uint32_t tag) {
    char s[5];
    for (int i = 0; i < 4; ++i) {
        char c = static_cast<char>((tag >> (i * 8)) & 0xFFU);
        s[i] = (c >= 0x20 && c <= 0x7E) ? c : '.';
    }
    s[4] = '\0';
    return QString::fromLatin1(s);
}

class ParagonTelemetryWindow : public QMainWindow {
public:
    ParagonTelemetryWindow(QApplication &app, const QString &appDir)
        : QMainWindow(nullptr), m_app(app), m_appDir(appDir) {
        setWindowTitle(QStringLiteral("Paragon Telemetry Terminal (PRGNMON)"));
        setFixedSize(640, 440);

        auto *central = new QWidget(this);
        auto *rootLay = new QVBoxLayout(central);

        /* Top Filter & Control Toolbar */
        auto *topBar = new QHBoxLayout();
        m_pauseBtn = new QPushButton(QStringLiteral("Pause"), central);
        QObject::connect(m_pauseBtn, &QPushButton::clicked, this, [this]() { togglePause(); });
        topBar->addWidget(m_pauseBtn);

        const char *kChips[] = { "ALL", "BOOT64", "MM64", "WIN32K", "M68", "DBG" };
        for (const char *c : kChips) {
            auto *chip = new QPushButton(QString::fromLatin1(c), central);
            chip->setMaximumWidth(74);
            QString tag = QString::fromLatin1(c);
            QObject::connect(chip, &QPushButton::clicked, this, [this, tag]() { setTagFilter(tag); });
            topBar->addWidget(chip);
        }

        m_searchEdit = new QLineEdit(central);
        m_searchEdit->setPlaceholderText(QStringLiteral("Filter log text..."));
        QObject::connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() { rebuildTable(); });
        topBar->addWidget(m_searchEdit, 1);

        auto *btnExport = new QPushButton(QStringLiteral("Export Log..."), central);
        QObject::connect(btnExport, &QPushButton::clicked, this, [this]() { exportLogDialog(); });
        topBar->addWidget(btnExport);
        rootLay->addLayout(topBar);

        /* Split-Pane Main View: Left = Klog Terminal, Right = Live Telemetry Strip */
        auto *splitter = new QSplitter(Qt::Horizontal, central);

        m_logTable = new QTableWidget(0, 6, splitter);
        m_logTable->setHorizontalHeaderLabels({
            QStringLiteral("Seq"),
            QStringLiteral("Boot ms"),
            QStringLiteral("Delta ms"),
            QStringLiteral("Lvl"),
            QStringLiteral("Tag"),
            QStringLiteral("Message")
        });
        m_logTable->verticalHeader()->setVisible(false);
        m_logTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_logTable->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_logTable->horizontalHeader()->setStretchLastSection(true);
        m_logTable->setColumnWidth(0, 52);
        m_logTable->setColumnWidth(1, 70);
        m_logTable->setColumnWidth(2, 68);
        m_logTable->setColumnWidth(3, 52);
        m_logTable->setColumnWidth(4, 84);
        QFont mono(QStringLiteral("Courier New"), 9);
        m_logTable->setFont(mono);
        splitter->addWidget(m_logTable);

        /* Pinned Live Telemetry Strip */
        auto *strip = new QWidget(splitter);
        strip->setMinimumWidth(180);
        strip->setMaximumWidth(220);
        auto *stripLay = new QVBoxLayout(strip);

        auto *memBox = new QGroupBox(QStringLiteral("Memory & 4-State PFN"), strip);
        auto *memLay = new QVBoxLayout(memBox);
        m_commitLbl = new QLabel(QStringLiteral("Commit: -- / --"), memBox);
        m_pfnLbl    = new QLabel(QStringLiteral("PFN Z/F/A/S: --"), memBox);
        memLay->addWidget(m_commitLbl);
        memLay->addWidget(m_pfnLbl);
        stripLay->addWidget(memBox);

        auto *cpuBox = new QGroupBox(QStringLiteral("RDTSC CPU & Subsystem"), strip);
        auto *cpuLay = new QVBoxLayout(cpuBox);
        m_rdtscLbl = new QLabel(QStringLiteral("User/Kern/IRQ/DPC: --"), cpuBox);
        m_gdiLbl   = new QLabel(QStringLiteral("Shadow GDI: --"), cpuBox);
        m_wlLbl    = new QLabel(QStringLiteral("WINLOGON Restarts: --"), cpuBox);
        cpuLay->addWidget(m_rdtscLbl);
        cpuLay->addWidget(m_gdiLbl);
        cpuLay->addWidget(m_wlLbl);
        stripLay->addWidget(cpuBox);

        auto *poolBox = new QGroupBox(QStringLiteral("Top Kernel Pool Tags"), strip);
        auto *poolLay = new QVBoxLayout(poolBox);
        m_poolTable = new QTableWidget(0, 3, poolBox);
        m_poolTable->setHorizontalHeaderLabels({ QStringLiteral("Tag"), QStringLiteral("Allocs"), QStringLiteral("Bytes") });
        m_poolTable->verticalHeader()->setVisible(false);
        m_poolTable->horizontalHeader()->setStretchLastSection(true);
        m_poolTable->setColumnWidth(0, 56);
        m_poolTable->setColumnWidth(1, 56);
        poolLay->addWidget(m_poolTable);
        stripLay->addWidget(poolBox, 1);

        splitter->addWidget(strip);
        splitter->setSizes({ 670, 280 });
        rootLay->addWidget(splitter, 1);

        m_statusLbl = new QLabel(QStringLiteral("Replaying klog64..."), central);
        m_statusLbl->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        rootLay->addWidget(m_statusLbl);
        setCentralWidget(central);

        /* Initial full seq_id=0 replay + live 2 Hz telemetry & 4 Hz klog tail */
        pollKlog();
        pollTelemetryStrip();

        m_klogTimer = new QTimer(this);
        QObject::connect(m_klogTimer, &QTimer::timeout, this, [this]() { pollKlog(); });
        m_klogTimer->start(250);

        m_stripTimer = new QTimer(this);
        QObject::connect(m_stripTimer, &QTimer::timeout, this, [this]() { pollTelemetryStrip(); });
        m_stripTimer->start(500);
    }

    ~ParagonTelemetryWindow() override {
        if (m_klogTimer) m_klogTimer->stop();
        if (m_stripTimer) m_stripTimer->stop();
    }

    void logReady() {
        bool sawBoot = false;
        for (const auto &r : m_records) {
            if (QString::fromLatin1(r.tag).contains(QStringLiteral("BOOT"), Qt::CaseInsensitive) ||
                QString::fromLatin1(r.text).contains(QStringLiteral("BOOT64"), Qt::CaseInsensitive)) {
                sawBoot = true;
                break;
            }
        }
        monLog(QStringLiteral("[PRGNMON] READY RECORDS=%1 SAW_BOOT=%2 POOL_TAGS=%3 GDI_HANDLES=%4 RESPAWNS=%5")
                   .arg(m_records.size())
                   .arg(sawBoot ? 1 : 0)
                   .arg(m_lastPoolTagCount)
                   .arg(m_lastGdiActive)
                   .arg(m_lastRespawns));
    }

    bool exportLogToPath(const QString &path) {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            monLog(QStringLiteral("[PRGNMON] EXPORT_ERR=OPEN_FAILED PATH=%1").arg(path));
            return false;
        }
        uint32_t prevMs = 0;
        qint64 written = 0;
        for (size_t i = 0; i < m_records.size(); ++i) {
            const KlogRecord &r = m_records[i];
            uint32_t delta = (i == 0 || r.boot_ms < prevMs) ? 0U : (r.boot_ms - prevMs);
            prevMs = r.boot_ms;
            QString line = QStringLiteral("#%1 [%2ms +%3ms] [%4] [%5] %6\r\n")
                               .arg(r.seq_id)
                               .arg(r.boot_ms)
                               .arg(delta)
                               .arg(levelName(r.level),
                                    QString::fromLatin1(r.tag),
                                    QString::fromLatin1(r.text));
            QByteArray utf8 = line.toUtf8();
            written += f.write(utf8);
        }
        f.close();
        m_statusLbl->setText(QStringLiteral("Exported %1 records (%2 bytes) to %3")
                                 .arg(m_records.size()).arg(written).arg(path));
        monLog(QStringLiteral("[PRGNMON] EXPORT_OK=1 RECORDS=%1 BYTES=%2 PATH=%3")
                   .arg(m_records.size()).arg(written).arg(path));
        return true;
    }

protected:
    void keyPressEvent(QKeyEvent *ke) override {
        if (ke->key() == Qt::Key_O) {
            monLog(QStringLiteral("[PRGNMON_LIVE_PROBE] M72_LIVE_CAPTURE_OK"));
            pollKlog();
            bool captured = false;
            for (const auto &r : m_records) {
                if (QString::fromLatin1(r.text).contains(QStringLiteral("M72_LIVE_CAPTURE_OK"))) {
                    captured = true;
                    break;
                }
            }
            monLog(QStringLiteral("[PRGNMON] LIVE_CAPTURE=%1 TOTAL=%2").arg(captured ? 1 : 0).arg(m_records.size()));
            return;
        }
        if (ke->key() == Qt::Key_F) {
            QString nextTag = (m_activeTag == QStringLiteral("ALL")) ? QStringLiteral("MM64") : QStringLiteral("ALL");
            setTagFilter(nextTag);
            monLog(QStringLiteral("[PRGNMON] FILTER=%1 SHOWN=%2").arg(m_activeTag).arg(m_logTable->rowCount()));
            return;
        }
        if (ke->key() == Qt::Key_E) {
            exportLogToPath(m_appDir + QStringLiteral("/PRGNMON.LOG"));
            return;
        }
        if (ke->key() == Qt::Key_P) {
            togglePause();
            return;
        }
        if (ke->key() == Qt::Key_Escape) {
            monLog(QStringLiteral("[PRGNMON] CLEAN_EXIT=0"));
            m_app.quit();
            return;
        }
        QMainWindow::keyPressEvent(ke);
    }

private:
    void togglePause() {
        m_paused = !m_paused;
        m_pauseBtn->setText(m_paused ? QStringLiteral("Resume") : QStringLiteral("Pause"));
    }

    void setTagFilter(const QString &tag) {
        m_activeTag = tag;
        rebuildTable();
    }

    void exportLogDialog() {
        QString path = QFileDialog::getSaveFileName(
            this, QStringLiteral("Export Telemetry Log"),
            m_appDir + QStringLiteral("/PRGNMON.LOG"),
            QStringLiteral("Log Files (*.log *.txt)"));
        if (!path.isEmpty()) {
            exportLogToPath(path);
        }
    }

    bool matchesFilter(const KlogRecord &r) const {
        if (m_activeTag != QStringLiteral("ALL")) {
            QString rtag = QString::fromLatin1(r.tag);
            if (!rtag.contains(m_activeTag, Qt::CaseInsensitive)) return false;
        }
        QString q = m_searchEdit ? m_searchEdit->text().trimmed() : QString();
        if (!q.isEmpty()) {
            if (!QString::fromLatin1(r.text).contains(q, Qt::CaseInsensitive) &&
                !QString::fromLatin1(r.tag).contains(q, Qt::CaseInsensitive)) {
                return false;
            }
        }
        return true;
    }

    void appendTableRow(const KlogRecord &r, uint32_t deltaMs) {
        int row = m_logTable->rowCount();
        m_logTable->insertRow(row);
        m_logTable->setItem(row, 0, new QTableWidgetItem(QString::number(r.seq_id)));
        m_logTable->setItem(row, 1, new QTableWidgetItem(QString::number(r.boot_ms)));
        m_logTable->setItem(row, 2, new QTableWidgetItem(QStringLiteral("+%1").arg(deltaMs)));
        auto *lvlItem = new QTableWidgetItem(levelName(r.level));
        lvlItem->setForeground(levelColor(r.level));
        m_logTable->setItem(row, 3, lvlItem);
        m_logTable->setItem(row, 4, new QTableWidgetItem(QString::fromLatin1(r.tag)));
        m_logTable->setItem(row, 5, new QTableWidgetItem(QString::fromLatin1(r.text)));
    }

    void rebuildTable() {
        m_logTable->setRowCount(0);
        uint32_t prevMs = 0;
        for (size_t i = 0; i < m_records.size(); ++i) {
            const KlogRecord &r = m_records[i];
            uint32_t delta = (i == 0 || r.boot_ms < prevMs) ? 0U : (r.boot_ms - prevMs);
            prevMs = r.boot_ms;
            if (matchesFilter(r)) {
                appendTableRow(r, delta);
            }
        }
        if (!m_paused) {
            m_logTable->scrollToBottom();
        }
    }

    void pollKlog() {
        KlogRecord batch[32];
        bool addedAny = false;
        for (int iter = 0; iter < 32; ++iter) {
            KlogQueryReq req;
            std::memset(&req, 0, sizeof(req));
            req.CursorSeq = m_cursorSeq;
            req.WaitTimeoutMs = 0;
            uint64_t st = paragonSyscall(SYSCALL64_KLOG_QUERY,
                                         reinterpret_cast<uint64_t>(&req),
                                         reinterpret_cast<uint64_t>(batch),
                                         32ULL, 0ULL);
            if (st != 0ULL || req.ReturnedCount == 0U) break;
            for (uint32_t i = 0; i < req.ReturnedCount; ++i) {
                uint32_t prevMs = m_records.empty() ? batch[i].boot_ms : m_records.back().boot_ms;
                uint32_t delta = (batch[i].boot_ms >= prevMs) ? (batch[i].boot_ms - prevMs) : 0U;
                m_records.push_back(batch[i]);
                if (!m_paused && matchesFilter(batch[i])) {
                    appendTableRow(batch[i], delta);
                }
            }
            m_cursorSeq = req.NextSeq;
            addedAny = true;
            if (req.ReturnedCount < 32U) break;
        }
        if (addedAny && !m_paused) {
            m_logTable->scrollToBottom();
        }
        m_statusLbl->setText(QStringLiteral("Records: %1 | Shown: %2 | Filter: %3 | %4")
                                 .arg(m_records.size())
                                 .arg(m_logTable->rowCount())
                                 .arg(m_activeTag, m_paused ? QStringLiteral("PAUSED") : QStringLiteral("LIVE")));
    }

    void pollTelemetryStrip() {
        MmPfnStats mm;
        std::memset(&mm, 0, sizeof(mm));
        (void)paragonSyscall(SYSCALL64_MM_QUERY_STATS, reinterpret_cast<uint64_t>(&mm), 0, 0, 0);
        m_commitLbl->setText(QStringLiteral("Commit: %1 / %2 pg (%3 MiB)")
                                 .arg(mm.CommitChargePages)
                                 .arg(mm.CommitLimitPages)
                                 .arg((mm.CommitChargePages * 4ULL) / 1024ULL));
        m_pfnLbl->setText(QStringLiteral("PFN Z:%1 F:%2 A:%3 S:%4")
                              .arg(mm.ZeroedPages)
                              .arg(mm.FreePages)
                              .arg(mm.ActivePages)
                              .arg(mm.StandbyPages));

        M66ExecStats ex;
        std::memset(&ex, 0, sizeof(ex));
        (void)paragonSyscall(SYSCALL64_M66_QUERY_EXEC_STATS, reinterpret_cast<uint64_t>(&ex), 0, 0, 0);
        uint64_t total = ex.TotalTsc > 0 ? ex.TotalTsc : 1ULL;
        uint64_t irqPct = (ex.InterruptCycles * 100ULL) / total;
        uint64_t dpcPct = (ex.DpcCycles * 100ULL) / total;
        uint64_t thrPct = (ex.ThreadCycles * 100ULL) / total;
        m_rdtscLbl->setText(QStringLiteral("RDTSC Thr:%1% IRQ:%2% DPC:%3% CS:%4")
                                .arg(thrPct).arg(irqPct).arg(dpcPct).arg(ex.ContextSwitches));

        M67Win32kStats gdi;
        std::memset(&gdi, 0, sizeof(gdi));
        (void)paragonSyscall(SYSCALL64_M67_QUERY_STATS, reinterpret_cast<uint64_t>(&gdi), 0, 0, 0);
        m_lastGdiActive = gdi.ActiveGdiHandles;
        m_gdiLbl->setText(QStringLiteral("Shadow GDI: %1 active (peak %2)")
                              .arg(gdi.ActiveGdiHandles).arg(gdi.PeakGdiHandles));

        M68SupervisorStats wl;
        std::memset(&wl, 0, sizeof(wl));
        (void)paragonSyscall(SYSCALL64_M68_QUERY_STATS, reinterpret_cast<uint64_t>(&wl), 0, 0, 0);
        m_lastRespawns = wl.RespawnTotal;
        m_wlLbl->setText(QStringLiteral("WINLOGON Respawns:%1 Crashes:%2")
                             .arg(wl.RespawnTotal).arg(wl.CrashCount));

        PoolTagEntry tags[16];
        uint32_t tagCount = 0;
        std::memset(tags, 0, sizeof(tags));
        (void)paragonSyscall(SYSCALL64_SYSMON_POOL_TAGS,
                             reinterpret_cast<uint64_t>(tags), 16ULL,
                             reinterpret_cast<uint64_t>(&tagCount), 0ULL);
        if (tagCount > 16U) tagCount = 16U;
        m_lastPoolTagCount = tagCount;
        m_poolTable->setRowCount(static_cast<int>(tagCount));
        for (uint32_t i = 0; i < tagCount; ++i) {
            m_poolTable->setItem(static_cast<int>(i), 0, new QTableWidgetItem(tagToAscii(tags[i].Tag)));
            m_poolTable->setItem(static_cast<int>(i), 1, new QTableWidgetItem(QString::number(tags[i].ActiveAllocs)));
            m_poolTable->setItem(static_cast<int>(i), 2, new QTableWidgetItem(QString::number(tags[i].ActiveBytes)));
        }
    }

    QApplication &m_app;
    QString m_appDir;
    QTableWidget *m_logTable = nullptr;
    QTableWidget *m_poolTable = nullptr;
    QPushButton *m_pauseBtn = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    QLabel *m_commitLbl = nullptr;
    QLabel *m_pfnLbl = nullptr;
    QLabel *m_rdtscLbl = nullptr;
    QLabel *m_gdiLbl = nullptr;
    QLabel *m_wlLbl = nullptr;
    QLabel *m_statusLbl = nullptr;
    QTimer *m_klogTimer = nullptr;
    QTimer *m_stripTimer = nullptr;

    std::vector<KlogRecord> m_records;
    uint64_t m_cursorSeq = 0;
    QString m_activeTag = QStringLiteral("ALL");
    bool m_paused = false;
    uint32_t m_lastPoolTagCount = 0;
    uint32_t m_lastGdiActive = 0;
    uint32_t m_lastRespawns = 0;
};

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    const QString appDir = QCoreApplication::applicationDirPath();
    QCoreApplication::addLibraryPath(appDir);

    if (QStyle *breeze = QStyleFactory::create(QStringLiteral("breeze"))) {
        app.setStyle(breeze);
    }

    ParagonTelemetryWindow win(app, appDir);
    win.show();
    QTimer::singleShot(150, [&win]() { win.logReady(); });
    return app.exec();
}
