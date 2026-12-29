/* ============================================================================
 * Paragon OS M71 — Versioned MIT IParagonWidget QPluginLoader ABI
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Clean MIT C++/Qt 5.15.2 plugin interface for modular PARAGONSHELL.EXE
 * panel widgets loaded dynamically from \APEX\PARAGON\WIDGETS\*.dll.
 *
 * Hard Rules:
 *   - Pure Qt5Widgets + Win32 user-mode only (zero Qt5Qml/Qt5Quick/D-Bus).
 *   - Every plugin DLL uses a minimal pure-return DllMain (no loader-lock I/O).
 *   - Malformed/corrupt DLLs are skipped cleanly with OutputDebugStringA.
 * ============================================================================ */
#ifndef PARAGON_WIDGET_H
#define PARAGON_WIDGET_H

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QtPlugin>
#include <QtGui/QPalette>
#include <QtWidgets/QWidget>

#define PARAGON_WIDGET_IID         "org.paragonos.IParagonWidget/1.0"
#define PARAGON_WIDGET_ABI_VERSION 1

enum ParagonWidgetOrientation {
    PARAGON_ORIENT_HORIZONTAL = 1,
    PARAGON_ORIENT_VERTICAL   = 2,
    PARAGON_ORIENT_BOTH       = 3
};

enum ParagonShellEventType {
    PARAGON_EVT_NONE                = 0,
    PARAGON_EVT_WINDOW_CREATED      = 1,
    PARAGON_EVT_WINDOW_DESTROYED    = 2,
    PARAGON_EVT_WINDOW_ACTIVATED    = 3,
    PARAGON_EVT_WINDOW_REDRAW       = 4,
    PARAGON_EVT_TRAY_ADD            = 5,
    PARAGON_EVT_TRAY_MODIFY         = 6,
    PARAGON_EVT_TRAY_DELETE         = 7,
    PARAGON_EVT_DEVICE_CHANGE       = 8,
    PARAGON_EVT_DISPLAY_CHANGE      = 9,
    PARAGON_EVT_THEME_CHANGED       = 10,
    PARAGON_EVT_PRESET_CHANGED      = 11,
    PARAGON_EVT_MINIMIZE_ALL_TOGGLE = 12
};

struct ParagonShellEvent {
    ParagonShellEventType type = PARAGON_EVT_NONE;
    quint64 hwnd = 0;
    quint32 uid = 0;
    quint32 callbackMessage = 0;
    quint64 hicon = 0;
    int     screenWidth = 0;
    int     screenHeight = 0;
    bool    isDark = false;
    QString title;
    QString tip;
    QString presetName;
};

class IParagonShellHost {
public:
    virtual ~IParagonShellHost() = default;
    virtual bool    launchApp(const QString &exePath, const QString &args = QString()) = 0;
    virtual void    requestPowerAction(const QString &action) = 0;
    virtual void    switchPreset(const QString &presetName) = 0;
    virtual void    toggleTheme() = 0;
    virtual void    toggleShowDesktop() = 0;
    virtual void    activateWindow(quint64 hwnd) = 0;
    virtual void    forwardTrayClick(quint64 hwnd, quint32 uid, quint32 callbackMsg, bool rightClick) = 0;
    virtual int     utcOffsetMinutes() const = 0;
    virtual QString userName() const = 0;
    virtual QString computerName() const = 0;
    virtual bool    isDarkTheme() const = 0;
    virtual void    logDebug(const QString &message) = 0;
};

class IParagonWidget {
public:
    virtual ~IParagonWidget() = default;

    virtual int     abiVersion() const { return PARAGON_WIDGET_ABI_VERSION; }
    virtual QString widgetId() const = 0;
    virtual QString displayName() const = 0;
    virtual int     orientationSupported() const = 0;

    virtual QWidget *createWidget(QWidget *parent,
                                  IParagonShellHost *host,
                                  const QString &mode,
                                  int orientation,
                                  int fixedSizePx) = 0;

    virtual void applyTheme(QWidget *instance,
                            const QPalette &palette,
                            bool isDark) = 0;

    virtual void onShellEvent(QWidget *instance,
                              const ParagonShellEvent &event) = 0;
};

Q_DECLARE_INTERFACE(IParagonWidget, PARAGON_WIDGET_IID)

#endif /* PARAGON_WIDGET_H */
