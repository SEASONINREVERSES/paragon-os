/* ============================================================================
 * Paragon OS M71 — Declarative Multi-Panel Config & Multi-Edge WorkArea Solver
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 * ============================================================================ */
#include "paragon_panels.h"

#include <stdio.h>
#include <string.h>

static void pg_strcpy(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    if (!dst || cap == 0) return;
    if (src) {
        while (i + 1 < cap && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static char pg_tolower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static int pg_strieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (pg_tolower(*a) != pg_tolower(*b)) return 0;
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static uint32_t pg_clamp_thickness(uint32_t t) {
    if (t < PARAGON_PANEL_MIN_THICKNESS) return PARAGON_PANEL_MIN_THICKNESS;
    if (t > PARAGON_PANEL_MAX_THICKNESS) return PARAGON_PANEL_MAX_THICKNESS;
    return t;
}

static void pg_add_widget(PARAGON_PANEL_SPEC *p, const char *id, const char *mode, uint32_t size_px) {
    if (!p || p->widget_count >= PARAGON_MAX_WIDGETS_PER_PANEL) return;
    PARAGON_WIDGET_SPEC *w = &p->widgets[p->widget_count++];
    memset(w, 0, sizeof(*w));
    pg_strcpy(w->id, sizeof(w->id), id);
    pg_strcpy(w->mode, sizeof(w->mode), mode ? mode : "");
    w->size_px = size_px;
}

const char *ParagonPanelsPresetName(PARAGON_LAYOUT_PRESET preset) {
    switch (preset) {
        case PARAGON_PRESET_WINDOWS_TRADITIONAL: return "windows-traditional";
        case PARAGON_PRESET_TOP_BAR_DOCK:        return "top-bar-dock";
        case PARAGON_PRESET_GNOME2_SPLIT:        return "gnome2-split";
        case PARAGON_PRESET_UNITY_STYLE:         return "unity-style";
        default:                                 return "windows-traditional";
    }
}

int ParagonPanelsPresetFromName(const char *name, PARAGON_LAYOUT_PRESET *out_preset) {
    if (!name || !out_preset) return 0;
    if (pg_strieq(name, "windows-traditional") || pg_strieq(name, "windows") || pg_strieq(name, "default")) {
        *out_preset = PARAGON_PRESET_WINDOWS_TRADITIONAL;
        return 1;
    }
    if (pg_strieq(name, "top-bar-dock") || pg_strieq(name, "dock")) {
        *out_preset = PARAGON_PRESET_TOP_BAR_DOCK;
        return 1;
    }
    if (pg_strieq(name, "gnome2-split") || pg_strieq(name, "gnome2") || pg_strieq(name, "mate")) {
        *out_preset = PARAGON_PRESET_GNOME2_SPLIT;
        return 1;
    }
    if (pg_strieq(name, "unity-style") || pg_strieq(name, "unity")) {
        *out_preset = PARAGON_PRESET_UNITY_STYLE;
        return 1;
    }
    return 0;
}

void ParagonPanelsInitPreset(PARAGON_PANEL_CONFIG *cfg, PARAGON_LAYOUT_PRESET preset) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->version = 1U;
    pg_strcpy(cfg->preset_name, sizeof(cfg->preset_name), ParagonPanelsPresetName(preset));

    if (preset == PARAGON_PRESET_TOP_BAR_DOCK) {
        /* Top Bar + Floating Dock (zero Universal Top Menu) */
        PARAGON_PANEL_SPEC *top = &cfg->panels[cfg->panel_count++];
        pg_strcpy(top->id, sizeof(top->id), "top-bar");
        top->edge = PARAGON_EDGE_TOP;
        top->style = PARAGON_PANEL_FULL_WIDTH;
        top->thickness = 30U;
        top->margin_px = 0U;
        top->max_span_pct = 100U;
        top->enabled = 1U;
        pg_add_widget(top, "app-launcher", "compact", 0U);
        pg_add_widget(top, "quick-launch", "icon", 0U);
        pg_add_widget(top, "spacer", "expanding", 0U);
        pg_add_widget(top, "system-tray", "default", 0U);
        pg_add_widget(top, "clock-calendar", "default", 0U);

        PARAGON_PANEL_SPEC *dock = &cfg->panels[cfg->panel_count++];
        pg_strcpy(dock->id, sizeof(dock->id), "bottom-dock");
        dock->edge = PARAGON_EDGE_BOTTOM;
        dock->style = PARAGON_PANEL_FLOATING_DOCK;
        dock->thickness = 48U;
        dock->margin_px = 6U;
        dock->max_span_pct = 62U;
        dock->enabled = 1U;
        pg_add_widget(dock, "taskbar", "icon", 0U);
    } else if (preset == PARAGON_PRESET_GNOME2_SPLIT) {
        /* GNOME 2 / MATE Split */
        PARAGON_PANEL_SPEC *top = &cfg->panels[cfg->panel_count++];
        pg_strcpy(top->id, sizeof(top->id), "top-panel");
        top->edge = PARAGON_EDGE_TOP;
        top->style = PARAGON_PANEL_FULL_WIDTH;
        top->thickness = 30U;
        top->margin_px = 0U;
        top->max_span_pct = 100U;
        top->enabled = 1U;
        pg_add_widget(top, "app-launcher", "compact", 0U);
        pg_add_widget(top, "quick-launch", "icon", 0U);
        pg_add_widget(top, "spacer", "expanding", 0U);
        pg_add_widget(top, "system-tray", "default", 0U);
        pg_add_widget(top, "clock-calendar", "default", 0U);

        PARAGON_PANEL_SPEC *bot = &cfg->panels[cfg->panel_count++];
        pg_strcpy(bot->id, sizeof(bot->id), "bottom-panel");
        bot->edge = PARAGON_EDGE_BOTTOM;
        bot->style = PARAGON_PANEL_FULL_WIDTH;
        bot->thickness = 36U;
        bot->margin_px = 0U;
        bot->max_span_pct = 100U;
        bot->enabled = 1U;
        pg_add_widget(bot, "show-desktop", "default", 0U);
        pg_add_widget(bot, "taskbar", "classic", 0U);
    } else if (preset == PARAGON_PRESET_UNITY_STYLE) {
        /* Unity-Style: Left vertical icon dock + thin top status bar */
        PARAGON_PANEL_SPEC *top = &cfg->panels[cfg->panel_count++];
        pg_strcpy(top->id, sizeof(top->id), "top-status");
        top->edge = PARAGON_EDGE_TOP;
        top->style = PARAGON_PANEL_FULL_WIDTH;
        top->thickness = 28U;
        top->margin_px = 0U;
        top->max_span_pct = 100U;
        top->enabled = 1U;
        pg_add_widget(top, "spacer", "expanding", 0U);
        pg_add_widget(top, "system-tray", "default", 0U);
        pg_add_widget(top, "net-status", "default", 0U);
        pg_add_widget(top, "clock-calendar", "default", 0U);

        PARAGON_PANEL_SPEC *left = &cfg->panels[cfg->panel_count++];
        pg_strcpy(left->id, sizeof(left->id), "left-dock");
        left->edge = PARAGON_EDGE_LEFT;
        left->style = PARAGON_PANEL_FULL_WIDTH;
        left->thickness = 52U;
        left->margin_px = 0U;
        left->max_span_pct = 100U;
        left->enabled = 1U;
        pg_add_widget(left, "app-launcher", "icon", 0U);
        pg_add_widget(left, "taskbar", "icon", 0U);
        pg_add_widget(left, "spacer", "expanding", 0U);
        pg_add_widget(left, "usb-eject", "default", 0U);
    } else {
        /* Windows Traditional (Default) */
        PARAGON_PANEL_SPEC *bot = &cfg->panels[cfg->panel_count++];
        pg_strcpy(bot->id, sizeof(bot->id), "bottom-taskbar");
        bot->edge = PARAGON_EDGE_BOTTOM;
        bot->style = PARAGON_PANEL_FULL_WIDTH;
        bot->thickness = 40U;
        bot->margin_px = 0U;
        bot->max_span_pct = 100U;
        bot->enabled = 1U;
        pg_add_widget(bot, "app-launcher", "default", 0U);
        pg_add_widget(bot, "taskbar", "classic", 0U);
        pg_add_widget(bot, "spacer", "expanding", 0U);
        pg_add_widget(bot, "system-tray", "default", 0U);
        pg_add_widget(bot, "usb-eject", "default", 0U);
        pg_add_widget(bot, "net-status", "default", 0U);
        pg_add_widget(bot, "clock-calendar", "default", 0U);
    }
}

/* ---------------- Minimal Bounds-Checked JSON Scanner ---------------- */

typedef struct _JS_CURSOR {
    const char *buf;
    size_t len;
    size_t pos;
    int depth;
} JS_CURSOR;

static void js_skip_ws(JS_CURSOR *c) {
    while (c->pos < c->len) {
        char ch = c->buf[c->pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            c->pos++;
        } else {
            break;
        }
    }
}

static int js_consume(JS_CURSOR *c, char expected) {
    js_skip_ws(c);
    if (c->pos < c->len && c->buf[c->pos] == expected) {
        c->pos++;
        return 1;
    }
    return 0;
}

static int js_read_string(JS_CURSOR *c, char *out, size_t cap) {
    js_skip_ws(c);
    if (c->pos >= c->len || c->buf[c->pos] != '"') return 0;
    c->pos++;
    size_t n = 0;
    while (c->pos < c->len) {
        char ch = c->buf[c->pos++];
        if (ch == '"') {
            if (out && cap > 0) out[n] = '\0';
            return 1;
        }
        if (ch == '\\') {
            if (c->pos >= c->len) return 0;
            char esc = c->buf[c->pos++];
            switch (esc) {
                case '"':  ch = '"';  break;
                case '\\': ch = '\\'; break;
                case '/':  ch = '/';  break;
                case 'n':  ch = '\n'; break;
                case 'r':  ch = '\r'; break;
                case 't':  ch = '\t'; break;
                default:   ch = esc;  break;
            }
        }
        if (out && n + 1 < cap) out[n++] = ch;
    }
    return 0;
}

static int js_read_uint(JS_CURSOR *c, uint32_t *out) {
    js_skip_ws(c);
    if (c->pos >= c->len) return 0;
    int neg = 0;
    if (c->buf[c->pos] == '-') {
        neg = 1;
        c->pos++;
    }
    if (c->pos >= c->len || c->buf[c->pos] < '0' || c->buf[c->pos] > '9') return 0;
    uint64_t v = 0;
    while (c->pos < c->len && c->buf[c->pos] >= '0' && c->buf[c->pos] <= '9') {
        if (v < 0x10000000ULL) v = v * 10ULL + (uint64_t)(c->buf[c->pos] - '0');
        c->pos++;
    }
    if (out) *out = neg ? 0U : (uint32_t)v;
    return 1;
}

static int js_read_bool(JS_CURSOR *c, uint8_t *out) {
    js_skip_ws(c);
    if (c->pos + 4 <= c->len && memcmp(c->buf + c->pos, "true", 4) == 0) {
        c->pos += 4;
        if (out) *out = 1U;
        return 1;
    }
    if (c->pos + 5 <= c->len && memcmp(c->buf + c->pos, "false", 5) == 0) {
        c->pos += 5;
        if (out) *out = 0U;
        return 1;
    }
    return 0;
}

static int js_skip_value(JS_CURSOR *c);

static int js_skip_value(JS_CURSOR *c) {
    if (c->depth > 16) return 0;
    js_skip_ws(c);
    if (c->pos >= c->len) return 0;
    char ch = c->buf[c->pos];
    if (ch == '"') {
        return js_read_string(c, NULL, 0);
    }
    if (ch == '{') {
        c->pos++;
        c->depth++;
        if (js_consume(c, '}')) { c->depth--; return 1; }
        for (;;) {
            if (!js_read_string(c, NULL, 0)) return 0;
            if (!js_consume(c, ':')) return 0;
            if (!js_skip_value(c)) return 0;
            if (js_consume(c, ',')) continue;
            if (js_consume(c, '}')) { c->depth--; return 1; }
            return 0;
        }
    }
    if (ch == '[') {
        c->pos++;
        c->depth++;
        if (js_consume(c, ']')) { c->depth--; return 1; }
        for (;;) {
            if (!js_skip_value(c)) return 0;
            if (js_consume(c, ',')) continue;
            if (js_consume(c, ']')) { c->depth--; return 1; }
            return 0;
        }
    }
    if (ch == 't' || ch == 'f') {
        return js_read_bool(c, NULL);
    }
    if (ch == 'n' && c->pos + 4 <= c->len && memcmp(c->buf + c->pos, "null", 4) == 0) {
        c->pos += 4;
        return 1;
    }
    return js_read_uint(c, NULL);
}

static int js_parse_widget(JS_CURSOR *c, PARAGON_WIDGET_SPEC *w) {
    memset(w, 0, sizeof(*w));
    js_skip_ws(c);
    if (c->pos < c->len && c->buf[c->pos] == '"') {
        /* Shorthand string widget: "app-launcher" */
        return js_read_string(c, w->id, sizeof(w->id)) && w->id[0] != '\0';
    }
    if (!js_consume(c, '{')) return 0;
    if (js_consume(c, '}')) return 0;
    for (;;) {
        char key[32];
        if (!js_read_string(c, key, sizeof(key))) return 0;
        if (!js_consume(c, ':')) return 0;
        if (pg_strieq(key, "id")) {
            if (!js_read_string(c, w->id, sizeof(w->id))) return 0;
        } else if (pg_strieq(key, "mode")) {
            if (!js_read_string(c, w->mode, sizeof(w->mode))) return 0;
        } else if (pg_strieq(key, "size_px") || pg_strieq(key, "size")) {
            if (!js_read_uint(c, &w->size_px)) return 0;
        } else {
            if (!js_skip_value(c)) return 0;
        }
        if (js_consume(c, ',')) continue;
        if (js_consume(c, '}')) break;
        return 0;
    }
    return w->id[0] != '\0';
}

static int js_parse_panel(JS_CURSOR *c, PARAGON_PANEL_SPEC *p) {
    memset(p, 0, sizeof(*p));
    p->edge = PARAGON_EDGE_BOTTOM;
    p->style = PARAGON_PANEL_FULL_WIDTH;
    p->thickness = PARAGON_PANEL_DEFAULT_THICK;
    p->margin_px = 0U;
    p->max_span_pct = 100U;
    p->enabled = 1U;

    if (!js_consume(c, '{')) return 0;
    if (js_consume(c, '}')) return 0;
    for (;;) {
        char key[32];
        if (!js_read_string(c, key, sizeof(key))) return 0;
        if (!js_consume(c, ':')) return 0;
        if (pg_strieq(key, "id")) {
            if (!js_read_string(c, p->id, sizeof(p->id))) return 0;
        } else if (pg_strieq(key, "edge")) {
            char val[16];
            if (!js_read_string(c, val, sizeof(val))) return 0;
            if (pg_strieq(val, "top"))         p->edge = PARAGON_EDGE_TOP;
            else if (pg_strieq(val, "bottom")) p->edge = PARAGON_EDGE_BOTTOM;
            else if (pg_strieq(val, "left"))   p->edge = PARAGON_EDGE_LEFT;
            else if (pg_strieq(val, "right"))  p->edge = PARAGON_EDGE_RIGHT;
            else return 0;
        } else if (pg_strieq(key, "style")) {
            char val[24];
            if (!js_read_string(c, val, sizeof(val))) return 0;
            if (pg_strieq(val, "floating-dock") || pg_strieq(val, "dock") || pg_strieq(val, "floating")) {
                p->style = PARAGON_PANEL_FLOATING_DOCK;
            } else if (pg_strieq(val, "full-width") || pg_strieq(val, "full")) {
                p->style = PARAGON_PANEL_FULL_WIDTH;
            } else {
                return 0;
            }
        } else if (pg_strieq(key, "thickness")) {
            uint32_t t = PARAGON_PANEL_DEFAULT_THICK;
            if (!js_read_uint(c, &t)) return 0;
            p->thickness = pg_clamp_thickness(t);
        } else if (pg_strieq(key, "margin_px") || pg_strieq(key, "margin")) {
            uint32_t m = 0U;
            if (!js_read_uint(c, &m)) return 0;
            p->margin_px = (m > 24U) ? 24U : m;
        } else if (pg_strieq(key, "max_span_pct")) {
            uint32_t pct = 100U;
            if (!js_read_uint(c, &pct)) return 0;
            if (pct < 20U) pct = 20U;
            if (pct > 100U) pct = 100U;
            p->max_span_pct = pct;
        } else if (pg_strieq(key, "enabled")) {
            if (!js_read_bool(c, &p->enabled)) return 0;
        } else if (pg_strieq(key, "widgets")) {
            if (!js_consume(c, '[')) return 0;
            if (!js_consume(c, ']')) {
                for (;;) {
                    PARAGON_WIDGET_SPEC w;
                    if (!js_parse_widget(c, &w)) return 0;
                    if (p->widget_count < PARAGON_MAX_WIDGETS_PER_PANEL) {
                        p->widgets[p->widget_count++] = w;
                    }
                    if (js_consume(c, ',')) continue;
                    if (js_consume(c, ']')) break;
                    return 0;
                }
            }
        } else {
            if (!js_skip_value(c)) return 0;
        }
        if (js_consume(c, ',')) continue;
        if (js_consume(c, '}')) break;
        return 0;
    }
    if (p->id[0] == '\0') pg_strcpy(p->id, sizeof(p->id), "panel");
    p->thickness = pg_clamp_thickness(p->thickness);
    return 1;
}

int ParagonPanelsParseJson(const char *json_text, size_t json_len, PARAGON_PANEL_CONFIG *out_cfg) {
    if (!out_cfg) return 0;
    ParagonPanelsInitPreset(out_cfg, PARAGON_PRESET_WINDOWS_TRADITIONAL);
    if (!json_text || json_len == 0 || json_len > 65536U) return 0;

    PARAGON_PANEL_CONFIG parsed;
    memset(&parsed, 0, sizeof(parsed));
    parsed.version = 1U;
    pg_strcpy(parsed.preset_name, sizeof(parsed.preset_name), "custom");

    JS_CURSOR cur = { json_text, json_len, 0U, 0 };
    if (!js_consume(&cur, '{')) return 0;
    if (js_consume(&cur, '}')) return 0;

    int has_panels = 0;
    for (;;) {
        char key[32];
        if (!js_read_string(&cur, key, sizeof(key))) return 0;
        if (!js_consume(&cur, ':')) return 0;
        if (pg_strieq(key, "version")) {
            if (!js_read_uint(&cur, &parsed.version)) return 0;
        } else if (pg_strieq(key, "preset")) {
            if (!js_read_string(&cur, parsed.preset_name, sizeof(parsed.preset_name))) return 0;
        } else if (pg_strieq(key, "panels")) {
            has_panels = 1;
            if (!js_consume(&cur, '[')) return 0;
            if (!js_consume(&cur, ']')) {
                for (;;) {
                    PARAGON_PANEL_SPEC p;
                    if (!js_parse_panel(&cur, &p)) return 0;
                    if (parsed.panel_count < PARAGON_MAX_PANELS) {
                        parsed.panels[parsed.panel_count++] = p;
                    }
                    if (js_consume(&cur, ',')) continue;
                    if (js_consume(&cur, ']')) break;
                    return 0;
                }
            }
        } else {
            if (!js_skip_value(&cur)) return 0;
        }
        if (js_consume(&cur, ',')) continue;
        if (js_consume(&cur, '}')) break;
        return 0;
    }

    if (!has_panels || parsed.panel_count == 0U) {
        PARAGON_LAYOUT_PRESET pr;
        if (ParagonPanelsPresetFromName(parsed.preset_name, &pr)) {
            ParagonPanelsInitPreset(out_cfg, pr);
            return 1;
        }
        return 0;
    }

    *out_cfg = parsed;
    return 1;
}

static const char *pg_edge_str(PARAGON_PANEL_EDGE e) {
    switch (e) {
        case PARAGON_EDGE_TOP:    return "top";
        case PARAGON_EDGE_BOTTOM: return "bottom";
        case PARAGON_EDGE_LEFT:   return "left";
        case PARAGON_EDGE_RIGHT:  return "right";
        default:                  return "bottom";
    }
}

static const char *pg_style_str(PARAGON_PANEL_STYLE s) {
    return (s == PARAGON_PANEL_FLOATING_DOCK) ? "floating-dock" : "full-width";
}

size_t ParagonPanelsToJson(const PARAGON_PANEL_CONFIG *cfg, char *out_buf, size_t out_cap) {
    if (!cfg || !out_buf || out_cap < 64U) return 0U;
    size_t pos = 0U;
    int n = snprintf(out_buf + pos, out_cap - pos,
                     "{\n  \"version\": %u,\n  \"preset\": \"%s\",\n  \"panels\": [\n",
                     cfg->version ? cfg->version : 1U,
                     cfg->preset_name[0] ? cfg->preset_name : "custom");
    if (n < 0 || (size_t)n >= out_cap - pos) return 0U;
    pos += (size_t)n;

    uint32_t pcount = cfg->panel_count > PARAGON_MAX_PANELS ? PARAGON_MAX_PANELS : cfg->panel_count;
    for (uint32_t i = 0; i < pcount; ++i) {
        const PARAGON_PANEL_SPEC *p = &cfg->panels[i];
        n = snprintf(out_buf + pos, out_cap - pos,
                     "    {\n"
                     "      \"id\": \"%s\",\n"
                     "      \"edge\": \"%s\",\n"
                     "      \"style\": \"%s\",\n"
                     "      \"thickness\": %u,\n"
                     "      \"margin_px\": %u,\n"
                     "      \"max_span_pct\": %u,\n"
                     "      \"enabled\": %s,\n"
                     "      \"widgets\": [\n",
                     p->id[0] ? p->id : "panel",
                     pg_edge_str(p->edge),
                     pg_style_str(p->style),
                     pg_clamp_thickness(p->thickness),
                     p->margin_px,
                     p->max_span_pct ? p->max_span_pct : 100U,
                     p->enabled ? "true" : "false");
        if (n < 0 || (size_t)n >= out_cap - pos) return 0U;
        pos += (size_t)n;

        uint32_t wcount = p->widget_count > PARAGON_MAX_WIDGETS_PER_PANEL
                              ? PARAGON_MAX_WIDGETS_PER_PANEL
                              : p->widget_count;
        for (uint32_t j = 0; j < wcount; ++j) {
            const PARAGON_WIDGET_SPEC *w = &p->widgets[j];
            n = snprintf(out_buf + pos, out_cap - pos,
                         "        {\"id\": \"%s\", \"mode\": \"%s\", \"size_px\": %u}%s\n",
                         w->id, w->mode, w->size_px, (j + 1U < wcount) ? "," : "");
            if (n < 0 || (size_t)n >= out_cap - pos) return 0U;
            pos += (size_t)n;
        }
        n = snprintf(out_buf + pos, out_cap - pos,
                     "      ]\n    }%s\n", (i + 1U < pcount) ? "," : "");
        if (n < 0 || (size_t)n >= out_cap - pos) return 0U;
        pos += (size_t)n;
    }

    n = snprintf(out_buf + pos, out_cap - pos, "  ]\n}\n");
    if (n < 0 || (size_t)n >= out_cap - pos) return 0U;
    pos += (size_t)n;
    return pos;
}

/* ---------------- Combined Multi-Edge SPI_SETWORKAREA Solver ---------------- */

int ParagonSolveWorkArea(const PARAGON_PANEL_CONFIG *cfg,
                         int32_t screen_w, int32_t screen_h,
                         PARAGON_RECT *out_work_area) {
    if (!cfg || !out_work_area || screen_w < PARAGON_WORKAREA_MIN_W || screen_h < PARAGON_WORKAREA_MIN_H) {
        return 0;
    }
    int32_t inset_top = 0, inset_bottom = 0, inset_left = 0, inset_right = 0;
    uint32_t pcount = cfg->panel_count > PARAGON_MAX_PANELS ? PARAGON_MAX_PANELS : cfg->panel_count;

    for (uint32_t i = 0; i < pcount; ++i) {
        const PARAGON_PANEL_SPEC *p = &cfg->panels[i];
        if (!p->enabled) continue;
        int32_t reserve = (int32_t)pg_clamp_thickness(p->thickness);
        if (p->style == PARAGON_PANEL_FLOATING_DOCK) {
            reserve += (int32_t)p->margin_px;
        }
        switch (p->edge) {
            case PARAGON_EDGE_TOP:    inset_top    += reserve; break;
            case PARAGON_EDGE_BOTTOM: inset_bottom += reserve; break;
            case PARAGON_EDGE_LEFT:   inset_left   += reserve; break;
            case PARAGON_EDGE_RIGHT:  inset_right  += reserve; break;
            default: break;
        }
    }

    /* Guarantee usable desktop >= PARAGON_WORKAREA_MIN_W x PARAGON_WORKAREA_MIN_H */
    int32_t max_h_insets = screen_w - PARAGON_WORKAREA_MIN_W;
    if (inset_left + inset_right > max_h_insets) {
        int32_t excess = (inset_left + inset_right) - max_h_insets;
        int32_t trim_r = (excess + 1) / 2;
        int32_t trim_l = excess - trim_r;
        inset_right = (inset_right > trim_r) ? (inset_right - trim_r) : 0;
        inset_left  = (inset_left  > trim_l) ? (inset_left  - trim_l) : 0;
    }
    int32_t max_v_insets = screen_h - PARAGON_WORKAREA_MIN_H;
    if (inset_top + inset_bottom > max_v_insets) {
        int32_t excess = (inset_top + inset_bottom) - max_v_insets;
        int32_t trim_b = (excess + 1) / 2;
        int32_t trim_t = excess - trim_b;
        inset_bottom = (inset_bottom > trim_b) ? (inset_bottom - trim_b) : 0;
        inset_top    = (inset_top    > trim_t) ? (inset_top    - trim_t) : 0;
    }

    out_work_area->left   = inset_left;
    out_work_area->top    = inset_top;
    out_work_area->right  = screen_w - inset_right;
    out_work_area->bottom = screen_h - inset_bottom;
    return 1;
}

int ParagonComputePanelRect(const PARAGON_PANEL_CONFIG *cfg,
                            uint32_t panel_idx,
                            int32_t screen_w, int32_t screen_h,
                            PARAGON_RECT *out_rect) {
    if (!cfg || !out_rect || panel_idx >= cfg->panel_count || panel_idx >= PARAGON_MAX_PANELS) {
        return 0;
    }
    if (screen_w < PARAGON_WORKAREA_MIN_W || screen_h < PARAGON_WORKAREA_MIN_H) return 0;
    const PARAGON_PANEL_SPEC *target = &cfg->panels[panel_idx];
    if (!target->enabled) return 0;

    /* Compute total top/bottom insets so left/right vertical panels tuck cleanly
     * between horizontal top/bottom panels with zero corner overlap. */
    int32_t top_total = 0, bottom_total = 0;
    int32_t offset_before = 0;
    for (uint32_t i = 0; i < cfg->panel_count && i < PARAGON_MAX_PANELS; ++i) {
        const PARAGON_PANEL_SPEC *p = &cfg->panels[i];
        if (!p->enabled) continue;
        int32_t thick = (int32_t)pg_clamp_thickness(p->thickness);
        int32_t res = thick + ((p->style == PARAGON_PANEL_FLOATING_DOCK) ? (int32_t)p->margin_px : 0);
        if (p->edge == PARAGON_EDGE_TOP)    top_total += res;
        if (p->edge == PARAGON_EDGE_BOTTOM) bottom_total += res;
        if (i < panel_idx && p->edge == target->edge) {
            offset_before += res;
        }
    }

    int32_t thick = (int32_t)pg_clamp_thickness(target->thickness);
    int32_t margin = (target->style == PARAGON_PANEL_FLOATING_DOCK) ? (int32_t)target->margin_px : 0;
    uint32_t span_pct = (target->max_span_pct >= 20U && target->max_span_pct <= 100U)
                            ? target->max_span_pct : 100U;

    if (target->edge == PARAGON_EDGE_TOP || target->edge == PARAGON_EDGE_BOTTOM) {
        int32_t w = (target->style == PARAGON_PANEL_FLOATING_DOCK)
                        ? (int32_t)(((int64_t)screen_w * (int64_t)span_pct) / 100LL)
                        : screen_w;
        if (w < 160) w = 160;
        if (w > screen_w) w = screen_w;
        int32_t x = (screen_w - w) / 2;
        if (target->edge == PARAGON_EDGE_TOP) {
            int32_t y = offset_before + margin;
            out_rect->left = x;
            out_rect->top = y;
            out_rect->right = x + w;
            out_rect->bottom = y + thick;
        } else {
            int32_t y = screen_h - offset_before - margin - thick;
            out_rect->left = x;
            out_rect->top = y;
            out_rect->right = x + w;
            out_rect->bottom = y + thick;
        }
    } else {
        int32_t avail_h = screen_h - top_total - bottom_total;
        if (avail_h < 120) avail_h = 120;
        int32_t h = (target->style == PARAGON_PANEL_FLOATING_DOCK)
                        ? (int32_t)(((int64_t)avail_h * (int64_t)span_pct) / 100LL)
                        : avail_h;
        if (h < 120) h = 120;
        if (h > avail_h) h = avail_h;
        int32_t y = top_total + (avail_h - h) / 2;
        if (target->edge == PARAGON_EDGE_LEFT) {
            int32_t x = offset_before + margin;
            out_rect->left = x;
            out_rect->top = y;
            out_rect->right = x + thick;
            out_rect->bottom = y + h;
        } else {
            int32_t x = screen_w - offset_before - margin - thick;
            out_rect->left = x;
            out_rect->top = y;
            out_rect->right = x + thick;
            out_rect->bottom = y + h;
        }
    }
    return 1;
}

void ParagonClampWindowToWorkArea(const PARAGON_RECT *work_area,
                                  int is_fullscreen,
                                  int32_t screen_w, int32_t screen_h,
                                  PARAGON_RECT *in_out_rect) {
    if (!in_out_rect) return;
    if (is_fullscreen) {
        in_out_rect->left = 0;
        in_out_rect->top = 0;
        in_out_rect->right = screen_w;
        in_out_rect->bottom = screen_h;
        return;
    }
    if (!work_area) return;
    if (in_out_rect->left < work_area->left)     in_out_rect->left = work_area->left;
    if (in_out_rect->top < work_area->top)       in_out_rect->top = work_area->top;
    if (in_out_rect->right > work_area->right)   in_out_rect->right = work_area->right;
    if (in_out_rect->bottom > work_area->bottom) in_out_rect->bottom = work_area->bottom;
}
