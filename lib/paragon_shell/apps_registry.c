/* ============================================================================
 * Paragon OS M72 (WO-M72 Rev 2) — Declarative App Launcher Registry Parser
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 * ============================================================================ */
#include "paragon_apps.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void cp_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1U;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void paragon_apps_load_defaults(PARAGON_APP_REGISTRY *out_reg) {
    if (!out_reg) return;
    memset(out_reg, 0, sizeof(*out_reg));

    static const struct {
        const char *name;
        const char *exe;
        const char *icon;
        const char *cat;
        const char *badge;
        uint32_t    rgb;
        int         pinned;
    } kDefaults[] = {
        { "File Explorer (APEXEXP)",      "\\APEX\\APEXEXP.EXE",    "system-file-manager",     "Files & Web",  "F",  0x2980B9U, 1 },
        { "Web Browser (APEXWEB)",        "\\APEX\\APEXWEB.EXE",    "internet-web-browser",    "Files & Web",  "W",  0x16A085U, 1 },
        { "Task Manager (APEXTMGR)",      "\\APEX\\APEXTMGR.EXE",   "utilities-system-monitor","System Tools", "T",  0x2C3E50U, 0 },
        { "Telemetry Monitor (PRGNMON)",  "\\APEX\\PRGNMON.EXE",    "utilities-terminal",      "System Tools", "M",  0x27AE60U, 1 },
        { "Command Prompt (CMD)",         "\\APEX\\CMD.EXE",        "utilities-terminal",      "System Tools", ">_", 0x34495EU, 1 },
        { "Disk Partitioner (DISKPART)",  "\\APEX\\DISKPART.EXE",   "drive-harddisk",          "System Tools", "D",  0xD35400U, 0 },
        { "Appearance Settings",          "\\APEX\\PARAGONSET.EXE", "preferences-desktop-theme","System Tools","S",  0x8E44ADU, 1 },
        { "Win32 Test App (EXTM28)",      "\\APEX\\EXTM28.EXE",     "applications-development","Diagnostics",  "X",  0x7F8C8DU, 0 },
    };

    size_t n = sizeof(kDefaults) / sizeof(kDefaults[0]);
    for (size_t i = 0; i < n && i < PARAGON_APPS_MAX_ENTRIES; ++i) {
        PARAGON_APP_ENTRY *e = &out_reg->entries[i];
        cp_str(e->display_name, sizeof(e->display_name), kDefaults[i].name);
        cp_str(e->exe_path, sizeof(e->exe_path), kDefaults[i].exe);
        cp_str(e->icon_name, sizeof(e->icon_name), kDefaults[i].icon);
        cp_str(e->category, sizeof(e->category), kDefaults[i].cat);
        cp_str(e->badge, sizeof(e->badge), kDefaults[i].badge);
        e->accent_rgb = kDefaults[i].rgb;
        e->pinned = kDefaults[i].pinned;
    }
    out_reg->count = (uint32_t)n;
    out_reg->used_fallback = 1;
}

/* Minimal strict JSON scanner for {"apps": [ { ... }, ... ]} */
typedef struct {
    const char *s;
    size_t      len;
    size_t      pos;
} JSCAN;

static void j_ws(JSCAN *j) {
    while (j->pos < j->len && isspace((unsigned char)j->s[j->pos])) j->pos++;
}

static int j_expect(JSCAN *j, char ch) {
    j_ws(j);
    if (j->pos < j->len && j->s[j->pos] == ch) {
        j->pos++;
        return 1;
    }
    return 0;
}

static int j_string(JSCAN *j, char *out, size_t cap) {
    j_ws(j);
    if (j->pos >= j->len || j->s[j->pos] != '"') return 0;
    j->pos++;
    size_t oi = 0;
    while (j->pos < j->len) {
        char c = j->s[j->pos++];
        if (c == '"') {
            if (out && cap > 0) out[oi] = '\0';
            return 1;
        }
        if (c == '\\') {
            if (j->pos >= j->len) return 0;
            char esc = j->s[j->pos++];
            switch (esc) {
                case '"':  c = '"'; break;
                case '\\': c = '\\'; break;
                case '/':  c = '/'; break;
                case 'n':  c = '\n'; break;
                case 'r':  c = '\r'; break;
                case 't':  c = '\t'; break;
                default:   c = esc; break;
            }
        }
        if (out && oi + 1U < cap) out[oi++] = c;
    }
    return 0;
}

static int j_skip_value(JSCAN *j) {
    j_ws(j);
    if (j->pos >= j->len) return 0;
    char c = j->s[j->pos];
    if (c == '"') return j_string(j, NULL, 0);
    if (c == '{') {
        j->pos++;
        j_ws(j);
        if (j->pos < j->len && j->s[j->pos] == '}') { j->pos++; return 1; }
        for (;;) {
            if (!j_string(j, NULL, 0)) return 0;
            if (!j_expect(j, ':')) return 0;
            if (!j_skip_value(j)) return 0;
            j_ws(j);
            if (j->pos < j->len && j->s[j->pos] == ',') { j->pos++; continue; }
            return j_expect(j, '}');
        }
    }
    if (c == '[') {
        j->pos++;
        j_ws(j);
        if (j->pos < j->len && j->s[j->pos] == ']') { j->pos++; return 1; }
        for (;;) {
            if (!j_skip_value(j)) return 0;
            j_ws(j);
            if (j->pos < j->len && j->s[j->pos] == ',') { j->pos++; continue; }
            return j_expect(j, ']');
        }
    }
    /* literal / number */
    size_t start = j->pos;
    while (j->pos < j->len) {
        char ch = j->s[j->pos];
        if (isalnum((unsigned char)ch) || ch == '-' || ch == '+' || ch == '.') {
            j->pos++;
        } else {
            break;
        }
    }
    return (j->pos > start);
}

static int j_bool(JSCAN *j, int *out) {
    j_ws(j);
    if (j->pos + 4 <= j->len && memcmp(j->s + j->pos, "true", 4) == 0) {
        j->pos += 4; *out = 1; return 1;
    }
    if (j->pos + 5 <= j->len && memcmp(j->s + j->pos, "false", 5) == 0) {
        j->pos += 5; *out = 0; return 1;
    }
    return 0;
}

static uint32_t parse_hex_color(const char *s, uint32_t def_rgb) {
    if (!s || !s[0]) return def_rgb;
    if (s[0] == '#') s++;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (!end || end == s) return def_rgb;
    return (uint32_t)(v & 0xFFFFFFUL);
}

static int parse_app_object(JSCAN *j, PARAGON_APP_ENTRY *e) {
    memset(e, 0, sizeof(*e));
    e->accent_rgb = 0x2980B9U;
    cp_str(e->category, sizeof(e->category), "Applications");

    if (!j_expect(j, '{')) return 0;
    j_ws(j);
    if (j->pos < j->len && j->s[j->pos] == '}') {
        j->pos++;
        return 0; /* empty entry invalid */
    }
    for (;;) {
        char key[48];
        if (!j_string(j, key, sizeof(key))) return 0;
        if (!j_expect(j, ':')) return 0;

        if (strcmp(key, "name") == 0 || strcmp(key, "display_name") == 0) {
            if (!j_string(j, e->display_name, sizeof(e->display_name))) return 0;
        } else if (strcmp(key, "exec") == 0 || strcmp(key, "exe_path") == 0) {
            if (!j_string(j, e->exe_path, sizeof(e->exe_path))) return 0;
        } else if (strcmp(key, "icon") == 0 || strcmp(key, "icon_name") == 0) {
            if (!j_string(j, e->icon_name, sizeof(e->icon_name))) return 0;
        } else if (strcmp(key, "category") == 0) {
            if (!j_string(j, e->category, sizeof(e->category))) return 0;
        } else if (strcmp(key, "badge") == 0) {
            if (!j_string(j, e->badge, sizeof(e->badge))) return 0;
        } else if (strcmp(key, "accent") == 0) {
            char hex[16];
            if (!j_string(j, hex, sizeof(hex))) return 0;
            e->accent_rgb = parse_hex_color(hex, 0x2980B9U);
        } else if (strcmp(key, "pinned") == 0) {
            if (!j_bool(j, &e->pinned)) return 0;
        } else {
            if (!j_skip_value(j)) return 0;
        }

        j_ws(j);
        if (j->pos < j->len && j->s[j->pos] == ',') { j->pos++; continue; }
        if (!j_expect(j, '}')) return 0;
        break;
    }

    if (!e->display_name[0] || !e->exe_path[0]) return 0;
    if (!e->badge[0]) {
        e->badge[0] = (char)toupper((unsigned char)e->display_name[0]);
        e->badge[1] = '\0';
    }
    return 1;
}

int paragon_apps_parse_json(const char *json_text, size_t len,
                            PARAGON_APP_REGISTRY *out_reg) {
    if (!out_reg) return 0;
    if (!json_text || len == 0) {
        paragon_apps_load_defaults(out_reg);
        return 0;
    }

    PARAGON_APP_REGISTRY tmp;
    memset(&tmp, 0, sizeof(tmp));

    JSCAN j = { json_text, len, 0 };
    if (!j_expect(&j, '{')) {
        paragon_apps_load_defaults(out_reg);
        return 0;
    }

    int found_apps = 0;
    j_ws(&j);
    if (j.pos < j.len && j.s[j.pos] != '}') {
        for (;;) {
            char key[48];
            if (!j_string(&j, key, sizeof(key))) {
                paragon_apps_load_defaults(out_reg);
                return 0;
            }
            if (!j_expect(&j, ':')) {
                paragon_apps_load_defaults(out_reg);
                return 0;
            }
            if (strcmp(key, "apps") == 0) {
                found_apps = 1;
                if (!j_expect(&j, '[')) {
                    paragon_apps_load_defaults(out_reg);
                    return 0;
                }
                j_ws(&j);
                if (j.pos < j.len && j.s[j.pos] == ']') {
                    j.pos++;
                } else {
                    for (;;) {
                        PARAGON_APP_ENTRY entry;
                        if (!parse_app_object(&j, &entry)) {
                            paragon_apps_load_defaults(out_reg);
                            return 0;
                        }
                        if (tmp.count < PARAGON_APPS_MAX_ENTRIES) {
                            tmp.entries[tmp.count++] = entry;
                        }
                        j_ws(&j);
                        if (j.pos < j.len && j.s[j.pos] == ',') { j.pos++; continue; }
                        if (!j_expect(&j, ']')) {
                            paragon_apps_load_defaults(out_reg);
                            return 0;
                        }
                        break;
                    }
                }
            } else {
                if (!j_skip_value(&j)) {
                    paragon_apps_load_defaults(out_reg);
                    return 0;
                }
            }
            j_ws(&j);
            if (j.pos < j.len && j.s[j.pos] == ',') { j.pos++; continue; }
            if (!j_expect(&j, '}')) {
                paragon_apps_load_defaults(out_reg);
                return 0;
            }
            break;
        }
    }

    if (!found_apps || tmp.count == 0) {
        paragon_apps_load_defaults(out_reg);
        return 0;
    }

    tmp.used_fallback = 0;
    *out_reg = tmp;
    return 1;
}

int paragon_apps_load_file(const char *path, PARAGON_APP_REGISTRY *out_reg) {
    if (!out_reg) return 0;
    if (!path || !path[0]) {
        paragon_apps_load_defaults(out_reg);
        return 0;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        paragon_apps_load_defaults(out_reg);
        return 0;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 262144L) {
        fclose(fp);
        paragon_apps_load_defaults(out_reg);
        return 0;
    }
    char *buf = (char *)malloc((size_t)sz + 1U);
    if (!buf) {
        fclose(fp);
        paragon_apps_load_defaults(out_reg);
        return 0;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = '\0';

    int ok = paragon_apps_parse_json(buf, got, out_reg);
    free(buf);
    return ok;
}
