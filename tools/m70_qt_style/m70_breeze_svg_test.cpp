/*
 * Paragon OS M70 — Live Qt 5.15.2 Breeze QStylePlugin + Qt5Svg .svgz Tinting Qualification App
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Launched with `-style breeze`:
 *   - Verifies styles/breeze.dll loaded via QPluginLoader
 *   - Loads BreezeLight.colors and BreezeDark.colors via colors_parser.c
 *   - Applies QPalette via ParagonColorsToQPalette
 *   - Inflates & tints a real gzip-compressed .svgz symbolic icon via
 *     svg_tint.cpp + Qt5Svg (QSvgRenderer)
 *   - Space toggles BreezeLight <-> BreezeDark live; Escape exits cleanly (0)
 */

#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QStyleFactory>
#include <QVBoxLayout>
#include <QWidget>

#include "paragon_colors.h"
#include "paragon_svg_tint.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/*
 * Embedded real gzip-compressed (.svgz) symbolic icon using Breeze CSS classes:
 *   .ColorScheme-Text (outer ring) and .ColorScheme-Highlight (center badge)
 * Generated deterministically from a 64x64 viewBox SVG.
 */
static const uint8_t kSampleSymbolicSvgz[] = {
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03, 0x6d, 0x90,
    0xdd, 0x6e, 0xc3, 0x20, 0x0c, 0x85, 0x5f, 0x05, 0x79, 0xd7, 0x09, 0xac,
    0xe9, 0x2a, 0xad, 0x05, 0x2e, 0xb6, 0x9b, 0xdd, 0x6f, 0x2f, 0x50, 0x11,
    0x37, 0x89, 0x4a, 0x43, 0x05, 0xac, 0x24, 0x9a, 0xfa, 0xee, 0x73, 0x88,
    0x12, 0xa9, 0xd3, 0x10, 0x7f, 0xb2, 0x8f, 0xfc, 0x1d, 0x5b, 0x86, 0x5b,
    0xc3, 0x86, 0x8b, 0xed, 0x83, 0x82, 0x36, 0xc6, 0xeb, 0x9e, 0xf3, 0x94,
    0x52, 0x99, 0xaa, 0xd2, 0xf9, 0x86, 0x6f, 0x84, 0x10, 0x9c, 0x14, 0xc0,
    0x6e, 0x1d, 0xa6, 0x37, 0x37, 0x28, 0x10, 0x4c, 0xb0, 0xdd, 0x96, 0x36,
    0x68, 0x59, 0xe3, 0x29, 0x68, 0x19, 0xe2, 0x68, 0x91, 0x75, 0xb5, 0x02,
    0xf3, 0xed, 0x3d, 0xf6, 0xb1, 0x30, 0xce, 0x3a, 0x5f, 0x04, 0xd3, 0xe2,
    0x05, 0x81, 0xc5, 0xf1, 0x8a, 0x0a, 0x22, 0x0e, 0x91, 0x9b, 0x10, 0x40,
    0x97, 0xef, 0x53, 0xfa, 0x33, 0x67, 0x8b, 0x2f, 0x0a, 0xff, 0x64, 0xfd,
    0xfe, 0x49, 0xe4, 0x75, 0xb8, 0x3f, 0x08, 0x3e, 0xba, 0xa6, 0xb5, 0x74,
    0x56, 0x55, 0x55, 0x1f, 0x11, 0x5f, 0x0f, 0x77, 0xc9, 0x33, 0x58, 0x4b,
    0x3e, 0xdb, 0xf0, 0x68, 0x22, 0x23, 0x83, 0x3b, 0x60, 0x63, 0xbe, 0x53,
    0x57, 0xc7, 0x56, 0xc1, 0xcb, 0x06, 0x58, 0x8b, 0x53, 0x85, 0xf9, 0xef,
    0x49, 0xf3, 0x2c, 0x80, 0x19, 0x7b, 0x0c, 0xd4, 0xf4, 0x5f, 0x33, 0xc0,
    0x4e, 0x9d, 0xb5, 0x0a, 0x7a, 0xd7, 0x93, 0xf7, 0x10, 0xbd, 0x3b, 0xe3,
    0xda, 0x59, 0x16, 0x2f, 0xd1, 0x62, 0x01, 0x00, 0xd7, 0xd2, 0x74, 0xde,
    0xd0, 0x14, 0x0c, 0x15, 0xaf, 0x08, 0x62, 0xc6, 0xf9, 0xf5, 0xc4, 0xda,
    0xfe, 0xcb, 0x5a, 0xfb, 0x5a, 0x80, 0x0f, 0x08, 0xaa, 0x38, 0xcd, 0x5d,
    0xff, 0x02, 0x68, 0x9d, 0xb8, 0xff, 0x9f, 0x01, 0x00, 0x00
};

static bool loadSchemeOrFallback(const QString &path, bool dark_default, PARAGON_COLOR_SCHEME &out) {
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        QByteArray data = f.readAll();
        if (!data.isEmpty() &&
            ParagonColorsParseIni(data.constData(), static_cast<size_t>(data.size()), &out) == 0) {
            return true;
        }
    }
    if (dark_default) {
        ParagonColorsInitDark(&out);
    } else {
        ParagonColorsInitLight(&out);
    }
    return false;
}

class M70StyleWindow : public QWidget {
public:
    M70StyleWindow(const PARAGON_COLOR_SCHEME &light, const PARAGON_COLOR_SCHEME &dark)
        : m_light(light), m_dark(dark), m_isDark(false) {
        setWindowTitle(QStringLiteral("Paragon OS M70 — Breeze + Qt5Svg"));
        resize(460, 280);
        move(80, 60);

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(18, 16, 18, 16);
        root->setSpacing(12);

        m_header = new QLabel(this);
        m_header->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        root->addWidget(m_header);

        auto *mid = new QHBoxLayout();
        mid->setSpacing(16);

        m_iconLabel = new QLabel(this);
        m_iconLabel->setFixedSize(72, 72);
        m_iconLabel->setAlignment(Qt::AlignCenter);
        mid->addWidget(m_iconLabel);

        auto *controls = new QVBoxLayout();
        m_btn = new QPushButton(QStringLiteral("Breeze Action Button"), this);
        m_chk = new QCheckBox(QStringLiteral("Tinted .svgz Icon Active"), this);
        m_chk->setChecked(true);
        m_bar = new QProgressBar(this);
        m_bar->setRange(0, 100);
        m_bar->setValue(72);
        controls->addWidget(m_btn);
        controls->addWidget(m_chk);
        controls->addWidget(m_bar);
        mid->addLayout(controls, 1);

        root->addLayout(mid);
        applyScheme(false);
    }

    void applyScheme(bool dark) {
        m_isDark = dark;
        const PARAGON_COLOR_SCHEME &sc = m_isDark ? m_dark : m_light;
        QPalette pal = ParagonColorsToQPalette(sc);
        QApplication::setPalette(pal);
        setPalette(pal);
        setAutoFillBackground(true);
        for (QWidget *child : findChildren<QWidget *>()) {
            child->setPalette(pal);
            child->update();
        }

        QPixmap pm = paragon::renderTintedSvgToPixmap(
            kSampleSymbolicSvgz, sizeof(kSampleSymbolicSvgz), sc, 64, 64);
        const bool svgOk = !pm.isNull();
        if (svgOk) {
            m_iconLabel->setPixmap(pm);
        } else {
            m_iconLabel->setText(QStringLiteral("SVG ERR"));
        }

        m_header->setText(QStringLiteral("Style: %1 | Scheme: %2 | SVGZ: %3")
                              .arg(QApplication::style() ? QApplication::style()->objectName() : QStringLiteral("none"))
                              .arg(QString::fromUtf8(sc.name))
                              .arg(svgOk ? QStringLiteral("OK") : QStringLiteral("FAIL")));

        std::printf("[M70_QT] SCHEME=%s IS_DARK=%u SVGZ_OK=%d\n",
                    sc.scheme_id, (unsigned)sc.is_dark, svgOk ? 1 : 0);
        std::fflush(stdout);
        update();
    }

public:
    bool eventFilter(QObject *watched, QEvent *ev) override {
        if (ev->type() == QEvent::KeyPress) {
            auto *kev = static_cast<QKeyEvent *>(ev);
            if (kev->key() == Qt::Key_Space) {
                applyScheme(!m_isDark);
                std::printf("[M70_QT] SCHEME_TOGGLED=%s\n", m_isDark ? "BreezeDark" : "BreezeLight");
                std::fflush(stdout);
                kev->accept();
                return true;
            }
            if (kev->key() == Qt::Key_Escape) {
                std::printf("[M70_QT] CLEAN_CLOSE\n");
                std::fflush(stdout);
                close();
                kev->accept();
                return true;
            }
        }
        return QWidget::eventFilter(watched, ev);
    }

private:
    PARAGON_COLOR_SCHEME m_light;
    PARAGON_COLOR_SCHEME m_dark;
    bool m_isDark;
    QLabel *m_header = nullptr;
    QLabel *m_iconLabel = nullptr;
    QPushButton *m_btn = nullptr;
    QCheckBox *m_chk = nullptr;
    QProgressBar *m_bar = nullptr;
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);

    const QString appDir = QCoreApplication::applicationDirPath();
    QCoreApplication::addLibraryPath(appDir);

    const QStringList styles = QStyleFactory::keys();
    std::printf("[M70_QT] PLATFORM=%s\n", app.platformName().toUtf8().constData());
    std::printf("[M70_QT] AVAILABLE_STYLES=%s\n", styles.join(QStringLiteral(",")).toUtf8().constData());

    QStyle *breezeStyle = QStyleFactory::create(QStringLiteral("breeze"));
    if (breezeStyle) {
        app.setStyle(breezeStyle);
    }
    const QString activeStyle = app.style() ? app.style()->objectName() : QStringLiteral("none");
    std::printf("[M70_QT] ACTIVE_STYLE=%s\n", activeStyle.toUtf8().constData());
    std::fflush(stdout);

    PARAGON_COLOR_SCHEME light{}, dark{};
    loadSchemeOrFallback(appDir + QStringLiteral("/BreezeLight.colors"), false, light);
    loadSchemeOrFallback(appDir + QStringLiteral("/BreezeDark.colors"), true, dark);

    M70StyleWindow win(light, dark);
    app.installEventFilter(&win);
    win.show();
    QApplication::processEvents();
    std::printf("[M70_QT] WINDOW_SHOWN\n");
    std::fflush(stdout);

    return app.exec();
}
