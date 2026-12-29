/* SPDX-License-Identifier: MIT */
#ifndef BREEZESETTINGS_H
#define BREEZESETTINGS_H

#include <QColor>
#include <QObject>

namespace Breeze {

class InternalSettings : public QObject {
public:
    enum EnumShadowSize {
        ShadowNone = 0,
        ShadowSmall,
        ShadowMedium,
        ShadowLarge,
        ShadowVeryLarge
    };

    explicit InternalSettings(QObject *parent = nullptr) : QObject(parent) {}
    void load() {}
    void save() {}

    int shadowSize() const { return ShadowNone; }
    int shadowStrength() const { return 255; }
    QColor shadowColor() const { return QColor(0, 0, 0); }
    bool outlineCloseButton() const { return false; }
    bool drawBackgroundGradient() const { return false; }
    bool drawBorderOnMaximizedWindows() const { return false; }
    bool drawTitleBarSeparator() const { return true; }
};

} /* namespace Breeze */

#endif /* BREEZESETTINGS_H */
