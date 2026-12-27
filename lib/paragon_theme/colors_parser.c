/*
 * Paragon OS — M70 Standalone KDE .colors INI Parser (Zero KConfig / Zero D-Bus)
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 */

#include "paragon_colors.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PARAGON_COLORS_MAX_BYTES (256U * 1024U)

static void copy_str_safe(char *dst, size_t dst_sz, const char *src, size_t src_len) {
    size_t n;
    if (!dst || dst_sz == 0U) {
        return;
    }
    n = (src_len < dst_sz - 1U) ? src_len : (dst_sz - 1U);
    if (n > 0U && src) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static int ascii_icmp(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    size_t i;
    if (alen != blen) {
        return -1;
    }
    for (i = 0; i < alen; ++i) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb) {
            return ca - cb;
        }
    }
    return 0;
}

static void trim_span(const char *src, size_t len, const char **out_p, size_t *out_len) {
    size_t s = 0;
    size_t e = len;
    while (s < e && isspace((unsigned char)src[s])) {
        s++;
    }
    while (e > s && isspace((unsigned char)src[e - 1U])) {
        e--;
    }
    *out_p = src + s;
    *out_len = e - s;
}

static int parse_rgb_triplet(const char *val, size_t len, uint32_t *out_argb) {
    int comps[4] = {0, 0, 0, 255};
    int count = 0;
    size_t i = 0;

    if (!val || len == 0U || !out_argb) {
        return -1;
    }

    /* Optional #RRGGBB or #AARRGGBB hex fallback */
    if (val[0] == '#' && (len == 7U || len == 9U)) {
        uint32_t acc = 0;
        for (i = 1U; i < len; ++i) {
            unsigned char c = (unsigned char)val[i];
            uint32_t d;
            if (c >= '0' && c <= '9') {
                d = (uint32_t)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                d = (uint32_t)(c - 'a' + 10U);
            } else if (c >= 'A' && c <= 'F') {
                d = (uint32_t)(c - 'A' + 10U);
            } else {
                return -1;
            }
            acc = (acc << 4) | d;
        }
        *out_argb = (len == 7U) ? (0xFF000000U | acc) : acc;
        return 0;
    }

    while (i < len && count < 4) {
        int v = 0;
        int digits = 0;
        while (i < len && isspace((unsigned char)val[i])) {
            i++;
        }
        while (i < len && isdigit((unsigned char)val[i])) {
            v = v * 10 + (val[i] - '0');
            if (v > 255) {
                v = 255;
            }
            digits++;
            i++;
        }
        if (digits == 0) {
            return -1;
        }
        comps[count++] = v;
        while (i < len && isspace((unsigned char)val[i])) {
            i++;
        }
        if (i < len) {
            if (val[i] != ',') {
                return -1;
            }
            i++;
        }
    }
    if (count < 3 || i < len) {
        return -1;
    }
    *out_argb = ParagonArgb((uint8_t)comps[3],
                            (uint8_t)comps[0],
                            (uint8_t)comps[1],
                            (uint8_t)comps[2]);
    return 0;
}

static int parse_int_span(const char *val, size_t len, int32_t *out_v) {
    char buf[32];
    char *endp = NULL;
    long v;
    if (!val || len == 0U || len >= sizeof(buf)) {
        return -1;
    }
    memcpy(buf, val, len);
    buf[len] = '\0';
    v = strtol(buf, &endp, 10);
    if (!endp || *endp != '\0') {
        return -1;
    }
    *out_v = (int32_t)v;
    return 0;
}

static int parse_milli_span(const char *val, size_t len, int32_t *out_milli) {
    int sign = 1;
    int32_t whole = 0;
    int32_t frac = 0;
    int32_t scale = 100;
    size_t i = 0;
    int seen_digit = 0;

    if (!val || len == 0U || !out_milli) {
        return -1;
    }
    if (val[0] == '-') {
        sign = -1;
        i = 1U;
    } else if (val[0] == '+') {
        i = 1U;
    }
    while (i < len && isdigit((unsigned char)val[i])) {
        whole = whole * 10 + (val[i] - '0');
        if (whole > 1000) {
            whole = 1000;
        }
        seen_digit = 1;
        i++;
    }
    if (i < len && val[i] == '.') {
        i++;
        while (i < len && isdigit((unsigned char)val[i])) {
            if (scale > 0) {
                frac += (val[i] - '0') * scale;
                scale /= 10;
            }
            seen_digit = 1;
            i++;
        }
    }
    if (!seen_digit || i < len) {
        return -1;
    }
    {
        int32_t total = sign * (whole * 1000 + frac);
        if (total < -1000) total = -1000;
        if (total > 1000) total = 1000;
        *out_milli = total;
    }
    return 0;
}

static int parse_bool_span(const char *val, size_t len, uint8_t *out_b) {
    if (ascii_icmp(val, len, "true") == 0 || ascii_icmp(val, len, "1") == 0) {
        *out_b = 1U;
        return 0;
    }
    if (ascii_icmp(val, len, "false") == 0 || ascii_icmp(val, len, "0") == 0) {
        *out_b = 0U;
        return 0;
    }
    return -1;
}

void ParagonColorsInitLight(PARAGON_COLOR_SCHEME *s) {
    PARAGON_COLOR_SET base;
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    copy_str_safe(s->name, sizeof(s->name), "Breeze Light", 12U);
    copy_str_safe(s->scheme_id, sizeof(s->scheme_id), "BreezeLight", 11U);
    s->shade_sort_column = 1U;
    s->contrast = 4U;
    s->is_dark = 0U;

    base.background_normal    = ParagonRgb(255, 255, 255);
    base.background_alternate = ParagonRgb(247, 247, 247);
    base.decoration_focus     = ParagonRgb(61, 174, 233);
    base.decoration_hover     = ParagonRgb(61, 174, 233);
    base.foreground_active    = ParagonRgb(61, 174, 233);
    base.foreground_inactive  = ParagonRgb(112, 125, 138);
    base.foreground_link      = ParagonRgb(41, 128, 185);
    base.foreground_negative  = ParagonRgb(218, 68, 83);
    base.foreground_neutral   = ParagonRgb(246, 116, 0);
    base.foreground_normal    = ParagonRgb(35, 38, 41);
    base.foreground_positive  = ParagonRgb(39, 174, 96);
    base.foreground_visited   = ParagonRgb(155, 89, 182);

    s->groups[PARAGON_CG_VIEW] = base;

    s->groups[PARAGON_CG_WINDOW] = base;
    s->groups[PARAGON_CG_WINDOW].background_normal    = ParagonRgb(239, 240, 241);
    s->groups[PARAGON_CG_WINDOW].background_alternate = ParagonRgb(227, 229, 231);

    s->groups[PARAGON_CG_BUTTON] = base;
    s->groups[PARAGON_CG_BUTTON].background_normal    = ParagonRgb(252, 252, 252);
    s->groups[PARAGON_CG_BUTTON].background_alternate = ParagonRgb(163, 212, 250);

    s->groups[PARAGON_CG_SELECTION] = base;
    s->groups[PARAGON_CG_SELECTION].background_normal    = ParagonRgb(61, 174, 233);
    s->groups[PARAGON_CG_SELECTION].background_alternate = ParagonRgb(163, 212, 250);
    s->groups[PARAGON_CG_SELECTION].foreground_normal    = ParagonRgb(255, 255, 255);
    s->groups[PARAGON_CG_SELECTION].foreground_active    = ParagonRgb(255, 255, 255);
    s->groups[PARAGON_CG_SELECTION].foreground_link      = ParagonRgb(253, 188, 75);
    s->groups[PARAGON_CG_SELECTION].foreground_negative  = ParagonRgb(176, 55, 69);
    s->groups[PARAGON_CG_SELECTION].foreground_neutral   = ParagonRgb(198, 92, 0);
    s->groups[PARAGON_CG_SELECTION].foreground_positive  = ParagonRgb(23, 104, 57);

    s->groups[PARAGON_CG_TOOLTIP] = base;
    s->groups[PARAGON_CG_TOOLTIP].background_normal    = ParagonRgb(247, 247, 247);
    s->groups[PARAGON_CG_TOOLTIP].background_alternate = ParagonRgb(239, 240, 241);

    s->groups[PARAGON_CG_COMPLEMENTARY] = base;
    s->groups[PARAGON_CG_COMPLEMENTARY].background_normal    = ParagonRgb(42, 46, 50);
    s->groups[PARAGON_CG_COMPLEMENTARY].background_alternate = ParagonRgb(27, 30, 32);
    s->groups[PARAGON_CG_COMPLEMENTARY].foreground_normal    = ParagonRgb(252, 252, 252);
    s->groups[PARAGON_CG_COMPLEMENTARY].foreground_inactive  = ParagonRgb(161, 169, 177);

    s->inactive_effects.color                  = ParagonRgb(112, 111, 110);
    s->inactive_effects.color_effect           = 2;
    s->inactive_effects.color_amount_milli     = 25;
    s->inactive_effects.contrast_effect        = 2;
    s->inactive_effects.contrast_amount_milli  = 100;
    s->inactive_effects.intensity_effect       = 0;
    s->inactive_effects.intensity_amount_milli = 0;
    s->inactive_effects.enable                 = 0U;
    s->inactive_effects.change_selection_color = 1U;

    s->disabled_effects.color                  = ParagonRgb(56, 56, 56);
    s->disabled_effects.color_effect           = 0;
    s->disabled_effects.color_amount_milli     = 0;
    s->disabled_effects.contrast_effect        = 1;
    s->disabled_effects.contrast_amount_milli  = 650;
    s->disabled_effects.intensity_effect       = 2;
    s->disabled_effects.intensity_amount_milli = 100;
    s->disabled_effects.enable                 = 1U;

    s->wm.active_background   = ParagonRgb(227, 229, 231);
    s->wm.active_foreground   = ParagonRgb(35, 38, 41);
    s->wm.active_blend        = ParagonRgb(227, 229, 231);
    s->wm.inactive_background = ParagonRgb(239, 240, 241);
    s->wm.inactive_foreground = ParagonRgb(112, 125, 138);
    s->wm.inactive_blend      = ParagonRgb(239, 240, 241);
}

void ParagonColorsInitDark(PARAGON_COLOR_SCHEME *s) {
    PARAGON_COLOR_SET base;
    if (!s) {
        return;
    }
    memset(s, 0, sizeof(*s));
    copy_str_safe(s->name, sizeof(s->name), "Breeze Dark", 11U);
    copy_str_safe(s->scheme_id, sizeof(s->scheme_id), "BreezeDark", 10U);
    s->shade_sort_column = 1U;
    s->contrast = 4U;
    s->is_dark = 1U;

    base.background_normal    = ParagonRgb(27, 30, 32);
    base.background_alternate = ParagonRgb(35, 38, 41);
    base.decoration_focus     = ParagonRgb(61, 174, 233);
    base.decoration_hover     = ParagonRgb(61, 174, 233);
    base.foreground_active    = ParagonRgb(61, 174, 233);
    base.foreground_inactive  = ParagonRgb(161, 169, 177);
    base.foreground_link      = ParagonRgb(29, 153, 243);
    base.foreground_negative  = ParagonRgb(218, 68, 83);
    base.foreground_neutral   = ParagonRgb(246, 116, 0);
    base.foreground_normal    = ParagonRgb(252, 252, 252);
    base.foreground_positive  = ParagonRgb(39, 174, 96);
    base.foreground_visited   = ParagonRgb(155, 89, 182);

    s->groups[PARAGON_CG_VIEW] = base;

    s->groups[PARAGON_CG_WINDOW] = base;
    s->groups[PARAGON_CG_WINDOW].background_normal    = ParagonRgb(42, 46, 50);
    s->groups[PARAGON_CG_WINDOW].background_alternate = ParagonRgb(49, 54, 59);

    s->groups[PARAGON_CG_BUTTON] = base;
    s->groups[PARAGON_CG_BUTTON].background_normal    = ParagonRgb(49, 54, 59);
    s->groups[PARAGON_CG_BUTTON].background_alternate = ParagonRgb(30, 87, 116);

    s->groups[PARAGON_CG_SELECTION] = base;
    s->groups[PARAGON_CG_SELECTION].background_normal    = ParagonRgb(61, 174, 233);
    s->groups[PARAGON_CG_SELECTION].background_alternate = ParagonRgb(30, 87, 116);
    s->groups[PARAGON_CG_SELECTION].foreground_normal    = ParagonRgb(252, 252, 252);
    s->groups[PARAGON_CG_SELECTION].foreground_active    = ParagonRgb(252, 252, 252);

    s->groups[PARAGON_CG_TOOLTIP] = base;
    s->groups[PARAGON_CG_TOOLTIP].background_normal    = ParagonRgb(49, 54, 59);
    s->groups[PARAGON_CG_TOOLTIP].background_alternate = ParagonRgb(42, 46, 50);

    s->groups[PARAGON_CG_COMPLEMENTARY] = s->groups[PARAGON_CG_WINDOW];

    s->inactive_effects.color                  = ParagonRgb(112, 111, 110);
    s->inactive_effects.color_effect           = 2;
    s->inactive_effects.color_amount_milli     = 25;
    s->inactive_effects.contrast_effect        = 2;
    s->inactive_effects.contrast_amount_milli  = 100;
    s->inactive_effects.intensity_effect       = 0;
    s->inactive_effects.intensity_amount_milli = 0;
    s->inactive_effects.enable                 = 0U;
    s->inactive_effects.change_selection_color = 1U;

    s->disabled_effects.color                  = ParagonRgb(56, 56, 56);
    s->disabled_effects.color_effect           = 0;
    s->disabled_effects.color_amount_milli     = 0;
    s->disabled_effects.contrast_effect        = 1;
    s->disabled_effects.contrast_amount_milli  = 650;
    s->disabled_effects.intensity_effect       = 2;
    s->disabled_effects.intensity_amount_milli = 100;
    s->disabled_effects.enable                 = 1U;

    s->wm.active_background   = ParagonRgb(49, 54, 59);
    s->wm.active_foreground   = ParagonRgb(252, 252, 252);
    s->wm.active_blend        = ParagonRgb(252, 252, 252);
    s->wm.inactive_background = ParagonRgb(42, 46, 50);
    s->wm.inactive_foreground = ParagonRgb(161, 169, 177);
    s->wm.inactive_blend      = ParagonRgb(161, 169, 177);
}

enum {
    SEC_UNKNOWN = 0,
    SEC_GENERAL,
    SEC_KDE,
    SEC_WM,
    SEC_FX_INACTIVE,
    SEC_FX_DISABLED,
    SEC_CG_VIEW,
    SEC_CG_WINDOW,
    SEC_CG_BUTTON,
    SEC_CG_SELECTION,
    SEC_CG_TOOLTIP,
    SEC_CG_COMPLEMENTARY
};

static int classify_section(const char *sec, size_t len) {
    if (ascii_icmp(sec, len, "General") == 0) return SEC_GENERAL;
    if (ascii_icmp(sec, len, "KDE") == 0) return SEC_KDE;
    if (ascii_icmp(sec, len, "WM") == 0) return SEC_WM;
    if (ascii_icmp(sec, len, "ColorEffects:Inactive") == 0) return SEC_FX_INACTIVE;
    if (ascii_icmp(sec, len, "ColorEffects:Disabled") == 0) return SEC_FX_DISABLED;
    if (ascii_icmp(sec, len, "Colors:View") == 0) return SEC_CG_VIEW;
    if (ascii_icmp(sec, len, "Colors:Window") == 0) return SEC_CG_WINDOW;
    if (ascii_icmp(sec, len, "Colors:Button") == 0) return SEC_CG_BUTTON;
    if (ascii_icmp(sec, len, "Colors:Selection") == 0) return SEC_CG_SELECTION;
    if (ascii_icmp(sec, len, "Colors:Tooltip") == 0) return SEC_CG_TOOLTIP;
    if (ascii_icmp(sec, len, "Colors:Complementary") == 0) return SEC_CG_COMPLEMENTARY;
    return SEC_UNKNOWN;
}

static void apply_color_set_key(PARAGON_COLOR_SET *cs,
                                const char *key, size_t klen,
                                const char *val, size_t vlen) {
    uint32_t c = 0;
    if (parse_rgb_triplet(val, vlen, &c) != 0) {
        return;
    }
    if (ascii_icmp(key, klen, "BackgroundNormal") == 0) cs->background_normal = c;
    else if (ascii_icmp(key, klen, "BackgroundAlternate") == 0) cs->background_alternate = c;
    else if (ascii_icmp(key, klen, "DecorationFocus") == 0) cs->decoration_focus = c;
    else if (ascii_icmp(key, klen, "DecorationHover") == 0) cs->decoration_hover = c;
    else if (ascii_icmp(key, klen, "ForegroundActive") == 0) cs->foreground_active = c;
    else if (ascii_icmp(key, klen, "ForegroundInactive") == 0) cs->foreground_inactive = c;
    else if (ascii_icmp(key, klen, "ForegroundLink") == 0) cs->foreground_link = c;
    else if (ascii_icmp(key, klen, "ForegroundNegative") == 0) cs->foreground_negative = c;
    else if (ascii_icmp(key, klen, "ForegroundNeutral") == 0) cs->foreground_neutral = c;
    else if (ascii_icmp(key, klen, "ForegroundNormal") == 0) cs->foreground_normal = c;
    else if (ascii_icmp(key, klen, "ForegroundPositive") == 0) cs->foreground_positive = c;
    else if (ascii_icmp(key, klen, "ForegroundVisited") == 0) cs->foreground_visited = c;
}

static void apply_effects_key(PARAGON_COLOR_EFFECTS *fx,
                              const char *key, size_t klen,
                              const char *val, size_t vlen) {
    uint32_t c = 0;
    int32_t iv = 0;
    uint8_t bv = 0;
    if (ascii_icmp(key, klen, "Color") == 0 && parse_rgb_triplet(val, vlen, &c) == 0) {
        fx->color = c;
    } else if (ascii_icmp(key, klen, "ColorEffect") == 0 && parse_int_span(val, vlen, &iv) == 0) {
        fx->color_effect = iv;
    } else if (ascii_icmp(key, klen, "ColorAmount") == 0 && parse_milli_span(val, vlen, &iv) == 0) {
        fx->color_amount_milli = iv;
    } else if (ascii_icmp(key, klen, "ContrastEffect") == 0 && parse_int_span(val, vlen, &iv) == 0) {
        fx->contrast_effect = iv;
    } else if (ascii_icmp(key, klen, "ContrastAmount") == 0 && parse_milli_span(val, vlen, &iv) == 0) {
        fx->contrast_amount_milli = iv;
    } else if (ascii_icmp(key, klen, "IntensityEffect") == 0 && parse_int_span(val, vlen, &iv) == 0) {
        fx->intensity_effect = iv;
    } else if (ascii_icmp(key, klen, "IntensityAmount") == 0 && parse_milli_span(val, vlen, &iv) == 0) {
        fx->intensity_amount_milli = iv;
    } else if (ascii_icmp(key, klen, "Enable") == 0 && parse_bool_span(val, vlen, &bv) == 0) {
        fx->enable = bv;
    } else if (ascii_icmp(key, klen, "ChangeSelectionColor") == 0 && parse_bool_span(val, vlen, &bv) == 0) {
        fx->change_selection_color = bv;
    }
}

int ParagonColorsParseIni(const char *ini_text,
                          size_t ini_len,
                          PARAGON_COLOR_SCHEME *out_scheme) {
    size_t pos = 0;
    int section = SEC_UNKNOWN;
    int recognized_sections = 0;

    if (!ini_text || ini_len == 0U || ini_len > PARAGON_COLORS_MAX_BYTES || !out_scheme) {
        return -1;
    }

    ParagonColorsInitLight(out_scheme);

    /* Skip optional UTF-8 BOM */
    if (ini_len >= 3U &&
        (unsigned char)ini_text[0] == 0xEFU &&
        (unsigned char)ini_text[1] == 0xBBU &&
        (unsigned char)ini_text[2] == 0xBFU) {
        pos = 3U;
    }

    while (pos < ini_len) {
        size_t line_start = pos;
        size_t line_end = pos;
        const char *line;
        size_t llen;

        while (line_end < ini_len && ini_text[line_end] != '\n' && ini_text[line_end] != '\r') {
            line_end++;
        }
        pos = line_end;
        while (pos < ini_len && (ini_text[pos] == '\n' || ini_text[pos] == '\r')) {
            pos++;
        }

        trim_span(ini_text + line_start, line_end - line_start, &line, &llen);
        if (llen == 0U || line[0] == '#' || line[0] == ';') {
            continue;
        }

        if (line[0] == '[') {
            const char *close_b = (const char *)memchr(line, ']', llen);
            if (!close_b) {
                section = SEC_UNKNOWN;
                continue;
            }
            /* Handle KConfig nested headers like [Colors:Header][Inactive] as unknown */
            if ((size_t)(close_b - line) + 1U < llen && close_b[1] == '[') {
                section = SEC_UNKNOWN;
                continue;
            }
            {
                const char *sname;
                size_t slen;
                trim_span(line + 1, (size_t)(close_b - (line + 1)), &sname, &slen);
                section = classify_section(sname, slen);
                if (section != SEC_UNKNOWN) {
                    recognized_sections++;
                }
            }
            continue;
        }

        if (section == SEC_UNKNOWN) {
            continue;
        }

        {
            const char *eq = (const char *)memchr(line, '=', llen);
            const char *key;
            const char *val;
            size_t klen;
            size_t vlen;
            if (!eq) {
                continue;
            }
            trim_span(line, (size_t)(eq - line), &key, &klen);
            trim_span(eq + 1, llen - (size_t)(eq - line) - 1U, &val, &vlen);
            if (klen == 0U) {
                continue;
            }

            switch (section) {
                case SEC_GENERAL:
                    if (ascii_icmp(key, klen, "Name") == 0) {
                        copy_str_safe(out_scheme->name, sizeof(out_scheme->name), val, vlen);
                    } else if (ascii_icmp(key, klen, "ColorScheme") == 0) {
                        copy_str_safe(out_scheme->scheme_id, sizeof(out_scheme->scheme_id), val, vlen);
                    } else if (ascii_icmp(key, klen, "shadeSortColumn") == 0) {
                        (void)parse_bool_span(val, vlen, &out_scheme->shade_sort_column);
                    }
                    break;
                case SEC_KDE: {
                    int32_t c = 0;
                    if (ascii_icmp(key, klen, "contrast") == 0 && parse_int_span(val, vlen, &c) == 0) {
                        if (c < 0) c = 0;
                        if (c > 10) c = 10;
                        out_scheme->contrast = (uint8_t)c;
                    }
                    break;
                }
                case SEC_WM: {
                    uint32_t c = 0;
                    if (parse_rgb_triplet(val, vlen, &c) == 0) {
                        if (ascii_icmp(key, klen, "activeBackground") == 0) out_scheme->wm.active_background = c;
                        else if (ascii_icmp(key, klen, "activeForeground") == 0) out_scheme->wm.active_foreground = c;
                        else if (ascii_icmp(key, klen, "activeBlend") == 0) out_scheme->wm.active_blend = c;
                        else if (ascii_icmp(key, klen, "inactiveBackground") == 0) out_scheme->wm.inactive_background = c;
                        else if (ascii_icmp(key, klen, "inactiveForeground") == 0) out_scheme->wm.inactive_foreground = c;
                        else if (ascii_icmp(key, klen, "inactiveBlend") == 0) out_scheme->wm.inactive_blend = c;
                    }
                    break;
                }
                case SEC_FX_INACTIVE:
                    apply_effects_key(&out_scheme->inactive_effects, key, klen, val, vlen);
                    break;
                case SEC_FX_DISABLED:
                    apply_effects_key(&out_scheme->disabled_effects, key, klen, val, vlen);
                    break;
                case SEC_CG_VIEW:
                    apply_color_set_key(&out_scheme->groups[PARAGON_CG_VIEW], key, klen, val, vlen);
                    break;
                case SEC_CG_WINDOW:
                    apply_color_set_key(&out_scheme->groups[PARAGON_CG_WINDOW], key, klen, val, vlen);
                    break;
                case SEC_CG_BUTTON:
                    apply_color_set_key(&out_scheme->groups[PARAGON_CG_BUTTON], key, klen, val, vlen);
                    break;
                case SEC_CG_SELECTION:
                    apply_color_set_key(&out_scheme->groups[PARAGON_CG_SELECTION], key, klen, val, vlen);
                    break;
                case SEC_CG_TOOLTIP:
                    apply_color_set_key(&out_scheme->groups[PARAGON_CG_TOOLTIP], key, klen, val, vlen);
                    break;
                case SEC_CG_COMPLEMENTARY:
                    apply_color_set_key(&out_scheme->groups[PARAGON_CG_COMPLEMENTARY], key, klen, val, vlen);
                    break;
                default:
                    break;
            }
        }
    }

    if (recognized_sections == 0) {
        return -2;
    }

    /* Compute is_dark from Window BackgroundNormal relative luma (BT.601) */
    {
        uint32_t wbg = out_scheme->groups[PARAGON_CG_WINDOW].background_normal;
        uint32_t r = (wbg >> 16) & 0xFFU;
        uint32_t g = (wbg >> 8) & 0xFFU;
        uint32_t b = wbg & 0xFFU;
        uint32_t luma = (299U * r + 587U * g + 114U * b) / 1000U;
        out_scheme->is_dark = (luma < 128U) ? 1U : 0U;
    }

    return 0;
}

static uint8_t clamp_u8(int32_t v) {
    if (v < 0) return 0U;
    if (v > 255) return 255U;
    return (uint8_t)v;
}

static uint32_t mix_argb(uint32_t a, uint32_t b, int32_t weight_b_milli) {
    int32_t w = weight_b_milli;
    int32_t inv;
    if (w < 0) w = 0;
    if (w > 1000) w = 1000;
    inv = 1000 - w;
    {
        int32_t r = (((int32_t)((a >> 16) & 0xFFU) * inv) + ((int32_t)((b >> 16) & 0xFFU) * w)) / 1000;
        int32_t g = (((int32_t)((a >> 8) & 0xFFU) * inv) + ((int32_t)((b >> 8) & 0xFFU) * w)) / 1000;
        int32_t bl = (((int32_t)(a & 0xFFU) * inv) + ((int32_t)(b & 0xFFU) * w)) / 1000;
        uint8_t al = (uint8_t)((a >> 24) & 0xFFU);
        return ParagonArgb(al, clamp_u8(r), clamp_u8(g), clamp_u8(bl));
    }
}

uint32_t ParagonColorsApplyEffects(uint32_t argb,
                                   uint32_t bg_argb,
                                   const PARAGON_COLOR_EFFECTS *fx,
                                   int is_foreground) {
    uint32_t c = argb;
    if (!fx) {
        return argb;
    }

    /* 1. Intensity effect (Shade/Darken/Lighten) */
    if (fx->intensity_effect != 0 && fx->intensity_amount_milli != 0) {
        int32_t amt = fx->intensity_amount_milli;
        if (amt < 0) amt = -amt;
        if (fx->intensity_effect == 2) { /* Darken */
            c = mix_argb(c, ParagonRgb(0, 0, 0), amt);
        } else if (fx->intensity_effect == 3) { /* Lighten */
            c = mix_argb(c, ParagonRgb(255, 255, 255), amt);
        } else if (fx->intensity_effect == 1) { /* Shade */
            if (fx->intensity_amount_milli > 0) {
                c = mix_argb(c, ParagonRgb(255, 255, 255), amt);
            } else {
                c = mix_argb(c, ParagonRgb(0, 0, 0), amt);
            }
        }
    }

    /* 2. Color effect (Desaturate / Fade / Tint) */
    if (fx->color_effect != 0 && fx->color_amount_milli > 0) {
        if (fx->color_effect == 1) { /* Desaturate */
            uint32_t r = (c >> 16) & 0xFFU;
            uint32_t g = (c >> 8) & 0xFFU;
            uint32_t b = c & 0xFFU;
            uint8_t gray = (uint8_t)((299U * r + 587U * g + 114U * b) / 1000U);
            c = mix_argb(c, ParagonRgb(gray, gray, gray), fx->color_amount_milli);
        } else if (fx->color_effect == 2 || fx->color_effect == 3) { /* Fade / Tint */
            c = mix_argb(c, fx->color, fx->color_amount_milli);
        }
    }

    /* 3. Contrast effect (foreground only: Fade or Tint toward background) */
    if (is_foreground && fx->contrast_effect != 0 && fx->contrast_amount_milli > 0) {
        c = mix_argb(c, bg_argb, fx->contrast_amount_milli);
    }

    return c;
}

void ParagonColorsToDecoOverride(const PARAGON_COLOR_SCHEME *scheme,
                                 PARAGON_DECO_COLOR_OVERRIDE *out_override) {
    if (!scheme || !out_override) {
        return;
    }
    out_override->active_titlebar_bg   = scheme->wm.active_background;
    out_override->active_titlebar_fg   = scheme->wm.active_foreground;
    out_override->inactive_titlebar_bg = scheme->wm.inactive_background;
    out_override->inactive_titlebar_fg = scheme->wm.inactive_foreground;
    out_override->accent_color         = scheme->groups[PARAGON_CG_SELECTION].background_normal;
    out_override->close_hover_bg       = scheme->groups[PARAGON_CG_WINDOW].foreground_negative;
    out_override->active_border_color  = mix_argb(scheme->wm.active_background,
                                                  scheme->groups[PARAGON_CG_WINDOW].foreground_normal,
                                                  220);
    out_override->inactive_border_color = mix_argb(scheme->wm.inactive_background,
                                                   scheme->groups[PARAGON_CG_WINDOW].foreground_inactive,
                                                   180);
    out_override->button_hover_bg      = mix_argb(scheme->wm.active_background,
                                                  scheme->wm.active_foreground,
                                                  160);
}

void ParagonColorToHex(uint32_t argb, char out_hex[8]) {
    static const char HEX[] = "0123456789abcdef";
    if (!out_hex) {
        return;
    }
    out_hex[0] = '#';
    out_hex[1] = HEX[(argb >> 20) & 0xFU];
    out_hex[2] = HEX[(argb >> 16) & 0xFU];
    out_hex[3] = HEX[(argb >> 12) & 0xFU];
    out_hex[4] = HEX[(argb >> 8) & 0xFU];
    out_hex[5] = HEX[(argb >> 4) & 0xFU];
    out_hex[6] = HEX[argb & 0xFU];
    out_hex[7] = '\0';
}
