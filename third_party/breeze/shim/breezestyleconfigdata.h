/* SPDX-License-Identifier: MIT */
#ifndef BREEZESTYLECONFIGDATA_H
#define BREEZESTYLECONFIGDATA_H

#include <QColor>
#include <QStringList>
#include <KSharedConfig>

namespace Breeze {

class StyleConfigData {
public:
    enum EnumShadowSize {
        ShadowNone = 0,
        ShadowSmall,
        ShadowMedium,
        ShadowLarge,
        ShadowVeryLarge
    };

    enum EnumMnemonicsMode {
        MN_NEVER = 0,
        MN_AUTO,
        MN_ALWAYS
    };

    enum EnumWindowDragMode {
        WD_NONE = 0,
        WD_MINIMAL,
        WD_FULL
    };

    static StyleConfigData *self() {
        static StyleConfigData inst;
        return &inst;
    }

    void load() {}
    KSharedConfig::Ptr sharedConfig() const { return KSharedConfig::openConfig(); }
    void save() {}

    static int shadowStrength() { return 255; }
    static int shadowSize() { return ShadowNone; }
    static QColor shadowColor() { return QColor(0, 0, 0); }
    static bool outlineCloseButton() { return false; }

    static bool animationsEnabled() { return self()->m_animationsEnabled; }
    static void setAnimationsEnabled(bool v) { self()->m_animationsEnabled = v; }
    static int animationSteps() { return 10; }
    static int animationsDuration() { return self()->m_animationsDuration; }
    static void setAnimationsDuration(int v) { self()->m_animationsDuration = v; }
    static bool stackedWidgetTransitionsEnabled() { return false; }
    static bool progressBarAnimated() { return true; }
    static int progressBarBusyStepDuration() { return 800; }
    static int scrollBarAddLineButtons() { return 0; }
    static int scrollBarSubLineButtons() { return 0; }
    static int mnemonicsMode() { return MN_AUTO; }
    static bool toolBarDrawItemSeparator() { return true; }
    static bool viewDrawFocusIndicator() { return true; }
    static bool sliderDrawTickMarks() { return true; }
    static bool viewDrawTreeBranchLines() { return true; }
    static bool viewInvertSortIndicator() { return true; }
    static bool tabBarDrawCenteredTabs() { return false; }
    static bool dockWidgetDrawFrame() { return false; }
    static bool sidePanelDrawFrame() { return false; }
    static bool menuItemDrawStrongFocus() { return true; }
    static int windowDragMode() { return WD_NONE; }
    static QStringList windowDragWhiteList() { return QStringList(); }
    static QStringList windowDragBlackList() { return QStringList(); }
    static bool splitterProxyEnabled() { return true; }
    static int splitterProxyWidth() { return 12; }
    static bool widgetExplorerEnabled() { return false; }
    static bool drawWidgetRects() { return false; }
    static int menuOpacity() { return 100; }

private:
    bool m_animationsEnabled = true;
    int m_animationsDuration = 100;
};

} /* namespace Breeze */

#endif /* BREEZESTYLECONFIGDATA_H */
