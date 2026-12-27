/*
 * Paragon OS — M70 Standalone KDE .colors Parser & Palette Converter
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 *
 * Zero KConfig, zero D-Bus, zero Ring 0 dependencies.
 * Covers all five KColorScheme groups (View, Window, Button, Selection,
 * Tooltip) plus Complementary, [ColorEffects:Inactive/Disabled], and [WM].
 */

#ifndef PARAGON_COLORS_H
#define PARAGON_COLORS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum _PARAGON_COLOR_GROUP {
    PARAGON_CG_VIEW          = 0,
    PARAGON_CG_WINDOW        = 1,
    PARAGON_CG_BUTTON        = 2,
    PARAGON_CG_SELECTION     = 3,
    PARAGON_CG_TOOLTIP       = 4,
    PARAGON_CG_COMPLEMENTARY = 5,
    PARAGON_CG_COUNT         = 6
} PARAGON_COLOR_GROUP;

typedef struct _PARAGON_COLOR_SET {
    uint32_t background_normal;    /* 0xAARRGGBB */
    uint32_t background_alternate;
    uint32_t decoration_focus;
    uint32_t decoration_hover;
    uint32_t foreground_active;
    uint32_t foreground_inactive;
    uint32_t foreground_link;
    uint32_t foreground_negative;
    uint32_t foreground_neutral;
    uint32_t foreground_normal;
    uint32_t foreground_positive;
    uint32_t foreground_visited;
} PARAGON_COLOR_SET;

typedef struct _PARAGON_COLOR_EFFECTS {
    uint32_t color;                /* 0xAARRGGBB */
    int32_t  color_effect;         /* 0=None, 1=Desaturate, 2=Fade, 3=Tint */
    int32_t  color_amount_milli;   /* 0..1000 (fixed-point thousandths) */
    int32_t  contrast_effect;      /* 0=None, 1=Fade, 2=Tint */
    int32_t  contrast_amount_milli;
    int32_t  intensity_effect;     /* 0=None, 1=Shade, 2=Darken, 3=Lighten */
    int32_t  intensity_amount_milli;
    uint8_t  enable;
    uint8_t  change_selection_color;
    uint8_t  reserved[2];
} PARAGON_COLOR_EFFECTS;

typedef struct _PARAGON_WM_COLORS {
    uint32_t active_background;
    uint32_t active_foreground;
    uint32_t active_blend;
    uint32_t inactive_background;
    uint32_t inactive_foreground;
    uint32_t inactive_blend;
} PARAGON_WM_COLORS;

typedef struct _PARAGON_COLOR_SCHEME {
    char                  name[64];
    char                  scheme_id[64];
    uint8_t               shade_sort_column;
    uint8_t               contrast;
    uint8_t               is_dark;
    uint8_t               reserved;
    PARAGON_COLOR_SET     groups[PARAGON_CG_COUNT];
    PARAGON_COLOR_EFFECTS inactive_effects;
    PARAGON_COLOR_EFFECTS disabled_effects;
    PARAGON_WM_COLORS     wm;
} PARAGON_COLOR_SCHEME;

/* Harmonized paragon-deco override struct derived from .colors [WM] & [Colors:Window] */
typedef struct _PARAGON_DECO_COLOR_OVERRIDE {
    uint32_t active_titlebar_bg;
    uint32_t active_titlebar_fg;
    uint32_t active_border_color;
    uint32_t inactive_titlebar_bg;
    uint32_t inactive_titlebar_fg;
    uint32_t inactive_border_color;
    uint32_t close_hover_bg;
    uint32_t button_hover_bg;
    uint32_t accent_color;
} PARAGON_DECO_COLOR_OVERRIDE;

static inline uint32_t ParagonRgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000U | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t ParagonArgb(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void ParagonColorsInitLight(PARAGON_COLOR_SCHEME *out_scheme);
void ParagonColorsInitDark(PARAGON_COLOR_SCHEME *out_scheme);

/*
 * Parse KDE .colors INI text into out_scheme.
 * Initializes out_scheme to Breeze Light defaults first so partial files
 * remain valid. Returns 0 on success, negative on invalid arguments or
 * completely empty/non-INI input (> 256 KiB rejected).
 */
int ParagonColorsParseIni(const char *ini_text,
                          size_t ini_len,
                          PARAGON_COLOR_SCHEME *out_scheme);

/*
 * Apply [ColorEffects:Inactive] or [ColorEffects:Disabled] dimming/tinting
 * to a foreground or background 0xAARRGGBB color.
 */
uint32_t ParagonColorsApplyEffects(uint32_t argb,
                                   uint32_t bg_argb,
                                   const PARAGON_COLOR_EFFECTS *fx,
                                   int is_foreground);

/*
 * Derive paragon-deco OS window decoration colors from a parsed .colors scheme.
 */
void ParagonColorsToDecoOverride(const PARAGON_COLOR_SCHEME *scheme,
                                 PARAGON_DECO_COLOR_OVERRIDE *out_override);

/*
 * Format an 0xAARRGGBB color as "#rrggbb" (requires out_hex >= 8 bytes).
 */
void ParagonColorToHex(uint32_t argb, char out_hex[8]);

#ifdef __cplusplus
} /* extern "C" */

#ifdef QT_GUI_LIB
#include <QColor>
#include <QPalette>

static inline QColor ParagonArgbToQColor(uint32_t argb) {
    return QColor((int)((argb >> 16) & 0xFFU),
                  (int)((argb >> 8) & 0xFFU),
                  (int)(argb & 0xFFU),
                  (int)((argb >> 24) & 0xFFU));
}

static inline QPalette ParagonColorsToQPalette(const PARAGON_COLOR_SCHEME &s) {
    QPalette pal;
    const PARAGON_COLOR_SET &win = s.groups[PARAGON_CG_WINDOW];
    const PARAGON_COLOR_SET &view = s.groups[PARAGON_CG_VIEW];
    const PARAGON_COLOR_SET &btn = s.groups[PARAGON_CG_BUTTON];
    const PARAGON_COLOR_SET &sel = s.groups[PARAGON_CG_SELECTION];
    const PARAGON_COLOR_SET &tip = s.groups[PARAGON_CG_TOOLTIP];

    auto setGroup = [&](QPalette::ColorGroup cg,
                        const PARAGON_COLOR_EFFECTS *fx,
                        bool apply_fx) {
        auto col = [&](uint32_t c, uint32_t bg, bool fg) -> QColor {
            if (!apply_fx || !fx) {
                return ParagonArgbToQColor(c);
            }
            return ParagonArgbToQColor(ParagonColorsApplyEffects(c, bg, fx, fg ? 1 : 0));
        };
        pal.setColor(cg, QPalette::Window,          col(win.background_normal, win.background_normal, false));
        pal.setColor(cg, QPalette::WindowText,      col(win.foreground_normal, win.background_normal, true));
        pal.setColor(cg, QPalette::Base,            col(view.background_normal, view.background_normal, false));
        pal.setColor(cg, QPalette::AlternateBase,   col(view.background_alternate, view.background_normal, false));
        pal.setColor(cg, QPalette::Text,            col(view.foreground_normal, view.background_normal, true));
        pal.setColor(cg, QPalette::Button,          col(btn.background_normal, btn.background_normal, false));
        pal.setColor(cg, QPalette::ButtonText,      col(btn.foreground_normal, btn.background_normal, true));
        pal.setColor(cg, QPalette::Highlight,       col(sel.background_normal, win.background_normal, false));
        pal.setColor(cg, QPalette::HighlightedText, col(sel.foreground_normal, sel.background_normal, true));
        pal.setColor(cg, QPalette::ToolTipBase,     col(tip.background_normal, tip.background_normal, false));
        pal.setColor(cg, QPalette::ToolTipText,     col(tip.foreground_normal, tip.background_normal, true));
        pal.setColor(cg, QPalette::Link,            col(view.foreground_link, view.background_normal, true));
        pal.setColor(cg, QPalette::LinkVisited,     col(view.foreground_visited, view.background_normal, true));
        pal.setColor(cg, QPalette::BrightText,      QColor(255, 255, 255));
        QColor wbg = pal.color(cg, QPalette::Window);
        pal.setColor(cg, QPalette::Light,           wbg.lighter(120));
        pal.setColor(cg, QPalette::Midlight,        wbg.lighter(110));
        pal.setColor(cg, QPalette::Mid,             wbg.darker(115));
        pal.setColor(cg, QPalette::Dark,            wbg.darker(145));
        pal.setColor(cg, QPalette::Shadow,          wbg.darker(180));
#if QT_VERSION >= QT_VERSION_CHECK(5, 12, 0)
        pal.setColor(cg, QPalette::PlaceholderText, col(view.foreground_inactive, view.background_normal, true));
#endif
    };

    setGroup(QPalette::Active, nullptr, false);
    setGroup(QPalette::Inactive, &s.inactive_effects, s.inactive_effects.enable != 0);
    setGroup(QPalette::Disabled, &s.disabled_effects, true);
    return pal;
}
#endif /* QT_GUI_LIB */

#endif /* __cplusplus */

#endif /* PARAGON_COLORS_H */
