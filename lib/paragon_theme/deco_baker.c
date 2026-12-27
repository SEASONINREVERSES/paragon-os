/* ============================================================================
 * Paragon OS Milestone 69 — Ring 3 / Host paragon-deco Atlas Baker (Clean MIT)
 * Parses declarative deco.ini / compact JSON manifests, provides 3 built-in
 * MIT presets (Paragon Breeze Light, Paragon Breeze Dark, Classic NT), and
 * rasterizes validated 32-bpp premultiplied ARGB non-client button/corner
 * atlases for submission to win32k.sys via SYSCALL64_M69_SET_NC_THEME_ATLAS.
 * ============================================================================ */

#include "apex_m69.h"

static void db_zero(void *p, SIZE_T n) {
    uint8_t *b = (uint8_t *)p;
    for (SIZE_T i = 0U; i < n; ++i) b[i] = 0U;
}

static void db_strlcpy(char *dst, const char *src, SIZE_T cap) {
    if (!dst || cap == 0U) return;
    SIZE_T i = 0U;
    if (src) {
        while (src[i] != '\0' && i + 1U < cap) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static BOOLEAN db_streq_ci(const char *a, const char *b) {
    if (!a || !b) return FALSE;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return FALSE;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static uint32_t db_parse_u32(const char *s, uint32_t fallback) {
    if (!s || !*s) return fallback;
    while (*s == ' ' || *s == '\t' || *s == '"') s++;
    uint32_t v = 0U;
    BOOLEAN any = FALSE;
    while (*s >= '0' && *s <= '9') {
        v = v * 10U + (uint32_t)(*s - '0');
        any = TRUE;
        s++;
    }
    return any ? v : fallback;
}

static uint32_t db_parse_hex_color(const char *s, uint32_t fallback) {
    if (!s || !*s) return fallback;
    while (*s == ' ' || *s == '\t' || *s == '"') s++;
    if (*s == '#') s++;
    else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    uint32_t v = 0U;
    uint32_t digits = 0U;
    while (*s) {
        uint32_t d;
        if (*s >= '0' && *s <= '9') d = (uint32_t)(*s - '0');
        else if (*s >= 'a' && *s <= 'f') d = (uint32_t)(*s - 'a' + 10);
        else if (*s >= 'A' && *s <= 'F') d = (uint32_t)(*s - 'A' + 10);
        else break;
        v = (v << 4) | d;
        digits++;
        s++;
    }
    if (digits == 6U) return 0xFF000000U | v;
    if (digits == 8U) return v;
    return fallback;
}

static void db_parse_button_order(const char *s, uint8_t out_order[4]) {
    uint32_t count = 0U;
    uint8_t tmp[4] = { M69_BTN_NONE, M69_BTN_NONE, M69_BTN_NONE, M69_BTN_NONE };
    if (!s) return;
    while (*s && count < 3U) {
        while (*s == ' ' || *s == '\t' || *s == ',' || *s == '"') s++;
        if (!*s) break;
        char tok[16];
        SIZE_T n = 0U;
        while (*s && *s != ',' && *s != ' ' && *s != '\t' && *s != '"' && n + 1U < sizeof(tok)) {
            tok[n++] = *s++;
        }
        tok[n] = '\0';
        if (db_streq_ci(tok, "min") || db_streq_ci(tok, "minimize")) {
            tmp[count++] = M69_BTN_MINIMIZE;
        } else if (db_streq_ci(tok, "max") || db_streq_ci(tok, "maximize")) {
            tmp[count++] = M69_BTN_MAXIMIZE;
        } else if (db_streq_ci(tok, "close")) {
            tmp[count++] = M69_BTN_CLOSE;
        }
    }
    if (count > 0U) {
        for (uint32_t i = 0U; i < 4U; ++i) out_order[i] = tmp[i];
    }
}

/* ============================================================================
 * 3 Built-In MIT paragon-deco Presets
 * ============================================================================ */
NTSTATUS ParagonDecoLoadBuiltinPreset(uint32_t preset_id, M69_DECO_METRICS *out_m) {
    if (!out_m || preset_id >= M69_DECO_PRESET_COUNT) {
        return STATUS_INVALID_PARAMETER;
    }
    db_zero(out_m, sizeof(*out_m));
    out_m->Magic   = M69_DECO_MAGIC;
    out_m->Version = M69_DECO_VERSION;
    out_m->ButtonOrder[0] = M69_BTN_MINIMIZE;
    out_m->ButtonOrder[1] = M69_BTN_MAXIMIZE;
    out_m->ButtonOrder[2] = M69_BTN_CLOSE;
    out_m->ButtonOrder[3] = M69_BTN_NONE;

    if (preset_id == M69_DECO_PRESET_BREEZE_LIGHT) {
        db_strlcpy(out_m->Name, "Paragon Breeze Light", sizeof(out_m->Name));
        out_m->BorderLeft           = 2U;
        out_m->BorderRight          = 2U;
        out_m->BorderBottom         = 2U;
        out_m->TitlebarHeight       = 28U;
        out_m->CornerRadius         = 4U;
        out_m->ButtonWidth          = 22U;
        out_m->ButtonHeight         = 20U;
        out_m->ButtonSpacing        = 4U;
        out_m->ActiveTitleBg        = 0xFFEFF0F1U;
        out_m->ActiveTitleBgRight   = 0xFFE3E5E7U;
        out_m->ActiveTitleFg        = 0xFF232629U;
        out_m->ActiveBorderColor    = 0xFF3DAEE9U;
        out_m->InactiveTitleBg      = 0xFFFAFAFAU;
        out_m->InactiveTitleBgRight = 0xFFF2F3F4U;
        out_m->InactiveTitleFg      = 0xFF7F8C8DU;
        out_m->InactiveBorderColor  = 0xFFBDC3C7U;
        out_m->ButtonNormalBg       = 0xFFE2E4E6U;
        out_m->ButtonHoverBg        = 0xFF3DAEE9U;
        out_m->ButtonPressedBg      = 0xFF2980B9U;
        out_m->CloseHoverBg         = 0xFFDA4453U;
        out_m->ClosePressedBg       = 0xFFB0303EU;
        out_m->ButtonGlyphColor     = 0xFF232629U;
        out_m->Flags                = 0U;
    } else if (preset_id == M69_DECO_PRESET_BREEZE_DARK) {
        db_strlcpy(out_m->Name, "Paragon Breeze Dark", sizeof(out_m->Name));
        out_m->BorderLeft           = 2U;
        out_m->BorderRight          = 2U;
        out_m->BorderBottom         = 2U;
        out_m->TitlebarHeight       = 28U;
        out_m->CornerRadius         = 4U;
        out_m->ButtonWidth          = 22U;
        out_m->ButtonHeight         = 20U;
        out_m->ButtonSpacing        = 4U;
        out_m->ActiveTitleBg        = 0xFF31363BU;
        out_m->ActiveTitleBgRight   = 0xFF232629U;
        out_m->ActiveTitleFg        = 0xFFEFF0F1U;
        out_m->ActiveBorderColor    = 0xFF3DAEE9U;
        out_m->InactiveTitleBg      = 0xFF232629U;
        out_m->InactiveTitleBgRight = 0xFF1B1E20U;
        out_m->InactiveTitleFg      = 0xFF7F8C8DU;
        out_m->InactiveBorderColor  = 0xFF4D545BU;
        out_m->ButtonNormalBg       = 0xFF3E444AU;
        out_m->ButtonHoverBg        = 0xFF3DAEE9U;
        out_m->ButtonPressedBg      = 0xFF2980B9U;
        out_m->CloseHoverBg         = 0xFFDA4453U;
        out_m->ClosePressedBg       = 0xFFB0303EU;
        out_m->ButtonGlyphColor     = 0xFFEFF0F1U;
        out_m->Flags                = 0U;
    } else {
        /* M69_DECO_PRESET_CLASSIC_NT */
        db_strlcpy(out_m->Name, "Classic NT", sizeof(out_m->Name));
        out_m->BorderLeft           = 4U;
        out_m->BorderRight          = 4U;
        out_m->BorderBottom         = 4U;
        out_m->TitlebarHeight       = 24U;
        out_m->CornerRadius         = 0U;
        out_m->ButtonWidth          = 18U;
        out_m->ButtonHeight         = 16U;
        out_m->ButtonSpacing        = 2U;
        out_m->ActiveTitleBg        = 0xFF0A246AU;
        out_m->ActiveTitleBgRight   = 0xFFA6CAF0U;
        out_m->ActiveTitleFg        = 0xFFFFFFFFU;
        out_m->ActiveBorderColor    = 0xFFD4D0C8U;
        out_m->InactiveTitleBg      = 0xFF808080U;
        out_m->InactiveTitleBgRight = 0xFFC0C0C0U;
        out_m->InactiveTitleFg      = 0xFFD4D0C8U;
        out_m->InactiveBorderColor  = 0xFF808080U;
        out_m->ButtonNormalBg       = 0xFFD4D0C8U;
        out_m->ButtonHoverBg        = 0xFFE4E0D8U;
        out_m->ButtonPressedBg      = 0xFFA0A0A0U;
        out_m->CloseHoverBg         = 0xFFD4D0C8U;
        out_m->ClosePressedBg       = 0xFFA0A0A0U;
        out_m->ButtonGlyphColor     = 0xFF000000U;
        out_m->Flags                = M69_DECO_FLAG_BEVELED_NT;
    }
    return STATUS_SUCCESS;
}

/* ============================================================================
 * Declarative Manifest Parser (deco.ini key=value or compact JSON key:value)
 * ============================================================================ */
NTSTATUS ParagonDecoParseManifest(const char *text, SIZE_T len, M69_DECO_METRICS *out_m) {
    if (!text || len == 0U || !out_m) return STATUS_INVALID_PARAMETER;

    /* Start from Breeze Dark defaults so omitted keys are always valid */
    (void)ParagonDecoLoadBuiltinPreset(M69_DECO_PRESET_BREEZE_DARK, out_m);

    SIZE_T pos = 0U;
    while (pos < len) {
        /* Skip whitespace, braces, comments */
        while (pos < len && (text[pos] == ' ' || text[pos] == '\t' ||
                             text[pos] == '\r' || text[pos] == '\n' ||
                             text[pos] == '{' || text[pos] == '}' ||
                             text[pos] == ',')) {
            pos++;
        }
        if (pos >= len) break;
        if (text[pos] == '#' || text[pos] == ';' || text[pos] == '[') {
            while (pos < len && text[pos] != '\n') pos++;
            continue;
        }

        /* Extract key */
        char key[40];
        SIZE_T kn = 0U;
        if (text[pos] == '"') pos++;
        while (pos < len && text[pos] != '=' && text[pos] != ':' &&
               text[pos] != '"' && text[pos] != '\n' && text[pos] != '\r') {
            if (kn + 1U < sizeof(key)) key[kn++] = text[pos];
            pos++;
        }
        while (kn > 0U && (key[kn - 1U] == ' ' || key[kn - 1U] == '\t')) kn--;
        key[kn] = '\0';

        while (pos < len && (text[pos] == '"' || text[pos] == ' ' || text[pos] == '\t')) pos++;
        if (pos >= len || (text[pos] != '=' && text[pos] != ':')) {
            while (pos < len && text[pos] != '\n') pos++;
            continue;
        }
        pos++; /* skip '=' or ':' */
        while (pos < len && (text[pos] == ' ' || text[pos] == '\t')) pos++;

        /* Extract value */
        char val[64];
        SIZE_T vn = 0U;
        BOOLEAN quoted = FALSE;
        if (pos < len && text[pos] == '"') { quoted = TRUE; pos++; }
        while (pos < len && text[pos] != '\n' && text[pos] != '\r') {
            if (quoted && text[pos] == '"') { pos++; break; }
            if (!quoted && (text[pos] == ',' || text[pos] == '}')) break;
            if (vn + 1U < sizeof(val)) val[vn++] = text[pos];
            pos++;
        }
        while (!quoted && vn > 0U && (val[vn - 1U] == ' ' || val[vn - 1U] == '\t')) vn--;
        val[vn] = '\0';

        if (db_streq_ci(key, "name")) {
            db_strlcpy(out_m->Name, val, sizeof(out_m->Name));
        } else if (db_streq_ci(key, "border_left")) {
            out_m->BorderLeft = db_parse_u32(val, out_m->BorderLeft);
        } else if (db_streq_ci(key, "border_right")) {
            out_m->BorderRight = db_parse_u32(val, out_m->BorderRight);
        } else if (db_streq_ci(key, "border_bottom")) {
            out_m->BorderBottom = db_parse_u32(val, out_m->BorderBottom);
        } else if (db_streq_ci(key, "titlebar_height")) {
            out_m->TitlebarHeight = db_parse_u32(val, out_m->TitlebarHeight);
        } else if (db_streq_ci(key, "corner_radius")) {
            out_m->CornerRadius = db_parse_u32(val, out_m->CornerRadius);
        } else if (db_streq_ci(key, "button_width")) {
            out_m->ButtonWidth = db_parse_u32(val, out_m->ButtonWidth);
        } else if (db_streq_ci(key, "button_height")) {
            out_m->ButtonHeight = db_parse_u32(val, out_m->ButtonHeight);
        } else if (db_streq_ci(key, "button_spacing")) {
            out_m->ButtonSpacing = db_parse_u32(val, out_m->ButtonSpacing);
        } else if (db_streq_ci(key, "button_order")) {
            db_parse_button_order(val, out_m->ButtonOrder);
        } else if (db_streq_ci(key, "active_titlebar_bg") || db_streq_ci(key, "activeBackground")) {
            out_m->ActiveTitleBg = db_parse_hex_color(val, out_m->ActiveTitleBg);
            out_m->ActiveTitleBgRight = out_m->ActiveTitleBg;
        } else if (db_streq_ci(key, "active_titlebar_bg_right")) {
            out_m->ActiveTitleBgRight = db_parse_hex_color(val, out_m->ActiveTitleBgRight);
        } else if (db_streq_ci(key, "active_titlebar_fg") || db_streq_ci(key, "activeForeground")) {
            out_m->ActiveTitleFg = db_parse_hex_color(val, out_m->ActiveTitleFg);
        } else if (db_streq_ci(key, "active_border")) {
            out_m->ActiveBorderColor = db_parse_hex_color(val, out_m->ActiveBorderColor);
        } else if (db_streq_ci(key, "inactive_titlebar_bg") || db_streq_ci(key, "inactiveBackground")) {
            out_m->InactiveTitleBg = db_parse_hex_color(val, out_m->InactiveTitleBg);
            out_m->InactiveTitleBgRight = out_m->InactiveTitleBg;
        } else if (db_streq_ci(key, "inactive_titlebar_fg") || db_streq_ci(key, "inactiveForeground")) {
            out_m->InactiveTitleFg = db_parse_hex_color(val, out_m->InactiveTitleFg);
        } else if (db_streq_ci(key, "inactive_border")) {
            out_m->InactiveBorderColor = db_parse_hex_color(val, out_m->InactiveBorderColor);
        } else if (db_streq_ci(key, "close_hover_bg")) {
            out_m->CloseHoverBg = db_parse_hex_color(val, out_m->CloseHoverBg);
        } else if (db_streq_ci(key, "button_hover_bg")) {
            out_m->ButtonHoverBg = db_parse_hex_color(val, out_m->ButtonHoverBg);
        } else if (db_streq_ci(key, "button_glyph")) {
            out_m->ButtonGlyphColor = db_parse_hex_color(val, out_m->ButtonGlyphColor);
        }
    }

    return ParagonDecoValidateMetrics(out_m);
}

/* ============================================================================
 * Premultiplied 32-bpp ARGB Atlas Baker
 * Atlas Layout (3 columns x 3 rows of ButtonWidth x ButtonHeight sprites):
 *   Col 0 = Minimize, Col 1 = Maximize, Col 2 = Close
 *   Row 0 = Normal,   Row 1 = Hover,    Row 2 = Pressed
 * ============================================================================ */
static void db_draw_btn_glyph(uint32_t *buf, uint32_t stride,
                              uint32_t bx, uint32_t by, uint32_t bw, uint32_t bh,
                              uint32_t btn_id, uint32_t bg, uint32_t fg, BOOLEAN beveled) {
    /* Fill background */
    for (uint32_t y = 0U; y < bh; ++y) {
        for (uint32_t x = 0U; x < bw; ++x) {
            buf[(by + y) * stride + (bx + x)] = bg;
        }
    }
    if (beveled && bw >= 4U && bh >= 4U) {
        for (uint32_t x = 0U; x < bw; ++x) {
            buf[by * stride + (bx + x)] = 0xFFFFFFFFU;
            buf[(by + bh - 1U) * stride + (bx + x)] = 0xFF404040U;
        }
        for (uint32_t y = 0U; y < bh; ++y) {
            buf[(by + y) * stride + bx] = 0xFFFFFFFFU;
            buf[(by + y) * stride + (bx + bw - 1U)] = 0xFF404040U;
        }
    }
    uint32_t cx = bw / 2U;
    uint32_t cy = bh / 2U;
    uint32_t half = (bw < bh ? bw : bh) / 4U;
    if (half < 2U) half = 2U;

    if (btn_id == M69_BTN_MINIMIZE) {
        uint32_t y = cy + half - 1U;
        if (y < bh) {
            for (uint32_t x = cx - half; x <= cx + half && x < bw; ++x) {
                buf[(by + y) * stride + (bx + x)] = fg;
            }
        }
    } else if (btn_id == M69_BTN_MAXIMIZE) {
        uint32_t x0 = cx - half, x1 = cx + half;
        uint32_t y0 = cy - half, y1 = cy + half;
        for (uint32_t x = x0; x <= x1 && x < bw; ++x) {
            if (y0 < bh) buf[(by + y0) * stride + (bx + x)] = fg;
            if (y0 + 1U < bh) buf[(by + y0 + 1U) * stride + (bx + x)] = fg;
            if (y1 < bh) buf[(by + y1) * stride + (bx + x)] = fg;
        }
        for (uint32_t y = y0; y <= y1 && y < bh; ++y) {
            if (x0 < bw) buf[(by + y) * stride + (bx + x0)] = fg;
            if (x1 < bw) buf[(by + y) * stride + (bx + x1)] = fg;
        }
    } else if (btn_id == M69_BTN_CLOSE) {
        for (int32_t d = -(int32_t)half; d <= (int32_t)half; ++d) {
            int32_t x1 = (int32_t)cx + d;
            int32_t y1 = (int32_t)cy + d;
            int32_t x2 = (int32_t)cx - d;
            if (x1 >= 0 && x1 < (int32_t)bw && y1 >= 0 && y1 < (int32_t)bh) {
                buf[(by + (uint32_t)y1) * stride + (bx + (uint32_t)x1)] = fg;
            }
            if (x2 >= 0 && x2 < (int32_t)bw && y1 >= 0 && y1 < (int32_t)bh) {
                buf[(by + (uint32_t)y1) * stride + (bx + (uint32_t)x2)] = fg;
            }
        }
    }
}

NTSTATUS ParagonDecoBakeAtlas(M69_DECO_METRICS *m, uint32_t *out_pixels, uint32_t max_bytes) {
    if (!m || !out_pixels) return STATUS_INVALID_PARAMETER;
    uint32_t aw = m->ButtonWidth * 3U;
    uint32_t ah = m->ButtonHeight * 3U;
    if (aw == 0U || ah == 0U || aw > M69_DECO_MAX_ATLAS_W || ah > M69_DECO_MAX_ATLAS_H) {
        return STATUS_INVALID_PARAMETER;
    }
    uint32_t bytes = aw * ah * 4U;
    if (bytes > max_bytes || bytes > M69_DECO_MAX_ATLAS_BYTES) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    m->AtlasWidth      = aw;
    m->AtlasHeight     = ah;
    m->AtlasPixelBytes = bytes;
    m->Flags          |= M69_DECO_FLAG_HAS_ATLAS;

    NTSTATUS vst = ParagonDecoValidateMetrics(m);
    if (!NT_SUCCESS(vst)) return vst;

    BOOLEAN bev = ((m->Flags & M69_DECO_FLAG_BEVELED_NT) != 0U) ? TRUE : FALSE;
    uint32_t btns[3] = { M69_BTN_MINIMIZE, M69_BTN_MAXIMIZE, M69_BTN_CLOSE };
    for (uint32_t col = 0U; col < 3U; ++col) {
        uint32_t bid = btns[col];
        uint32_t bgs[3] = {
            m->ButtonNormalBg,
            (bid == M69_BTN_CLOSE) ? m->CloseHoverBg : m->ButtonHoverBg,
            (bid == M69_BTN_CLOSE) ? m->ClosePressedBg : m->ButtonPressedBg
        };
        uint32_t fgs[3] = {
            m->ButtonGlyphColor,
            (bid == M69_BTN_CLOSE && !bev) ? 0xFFFFFFFFU : m->ButtonGlyphColor,
            (bid == M69_BTN_CLOSE && !bev) ? 0xFFFFFFFFU : m->ButtonGlyphColor
        };
        for (uint32_t row = 0U; row < 3U; ++row) {
            db_draw_btn_glyph(out_pixels, aw,
                              col * m->ButtonWidth, row * m->ButtonHeight,
                              m->ButtonWidth, m->ButtonHeight,
                              bid, bgs[row], fgs[row], bev);
        }
    }
    return STATUS_SUCCESS;
}
