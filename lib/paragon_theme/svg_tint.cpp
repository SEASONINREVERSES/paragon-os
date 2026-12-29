/*
 * Paragon OS — M70 MIT .svg/.svgz Loader, CSS current-color-scheme Tinting
 * & FAT32 Symlink Alias Resolver
 * Copyright (c) 2026 Paragon OS Project (MIT License)
 */

#include "paragon_svg_tint.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <zlib.h>

namespace paragon {

bool isSvgzBuffer(const uint8_t *data, size_t len) {
    return data != nullptr && len >= 2U && data[0] == 0x1FU && data[1] == 0x8BU;
}

bool inflateSvgzBuffer(const uint8_t *data,
                       size_t len,
                       std::string &out_svg,
                       size_t max_out_bytes) {
    out_svg.clear();
    if (!data || len == 0U || max_out_bytes == 0U) {
        return false;
    }

    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    zs.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(data));
    zs.avail_in = static_cast<uInt>(len);

    /* 16 + MAX_WBITS enables gzip header decoding */
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) {
        return false;
    }

    uint8_t chunk[16384];
    int ret = Z_OK;
    bool ok = false;

    while (ret == Z_OK) {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        ret = inflate(&zs, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            ok = false;
            break;
        }
        size_t produced = sizeof(chunk) - static_cast<size_t>(zs.avail_out);
        if (out_svg.size() + produced > max_out_bytes) {
            ok = false;
            break;
        }
        out_svg.append(reinterpret_cast<const char *>(chunk), produced);
        if (ret == Z_STREAM_END) {
            ok = true;
            break;
        }
    }

    inflateEnd(&zs);
    if (!ok) {
        out_svg.clear();
    }
    return ok;
}

std::string buildCurrentColorSchemeCss(const PARAGON_COLOR_SCHEME &scheme) {
    const PARAGON_COLOR_SET &win = scheme.groups[PARAGON_CG_WINDOW];
    const PARAGON_COLOR_SET &sel = scheme.groups[PARAGON_CG_SELECTION];
    const PARAGON_COLOR_SET &btn = scheme.groups[PARAGON_CG_BUTTON];
    const PARAGON_COLOR_SET &view = scheme.groups[PARAGON_CG_VIEW];

    char c_text[8], c_bg[8], c_hl[8], c_pos[8], c_neu[8], c_neg[8];
    char c_btntxt[8], c_btnbg[8], c_vtxt[8], c_vbg[8], c_accent[8];

    ParagonColorToHex(win.foreground_normal, c_text);
    ParagonColorToHex(win.background_normal, c_bg);
    ParagonColorToHex(sel.background_normal, c_hl);
    ParagonColorToHex(win.foreground_positive, c_pos);
    ParagonColorToHex(win.foreground_neutral, c_neu);
    ParagonColorToHex(win.foreground_negative, c_neg);
    ParagonColorToHex(btn.foreground_normal, c_btntxt);
    ParagonColorToHex(btn.background_normal, c_btnbg);
    ParagonColorToHex(view.foreground_normal, c_vtxt);
    ParagonColorToHex(view.background_normal, c_vbg);
    ParagonColorToHex(win.foreground_active, c_accent);

    std::string css;
    css.reserve(512);
    css += "<style id=\"current-color-scheme\" type=\"text/css\">";
    css += ".ColorScheme-Text{color:"; css += c_text; css += ";}";
    css += ".ColorScheme-Background{color:"; css += c_bg; css += ";}";
    css += ".ColorScheme-Highlight{color:"; css += c_hl; css += ";}";
    css += ".ColorScheme-PositiveText{color:"; css += c_pos; css += ";}";
    css += ".ColorScheme-NeutralText{color:"; css += c_neu; css += ";}";
    css += ".ColorScheme-NegativeText{color:"; css += c_neg; css += ";}";
    css += ".ColorScheme-ButtonText{color:"; css += c_btntxt; css += ";}";
    css += ".ColorScheme-ButtonBackground{color:"; css += c_btnbg; css += ";}";
    css += ".ColorScheme-ViewText{color:"; css += c_vtxt; css += ";}";
    css += ".ColorScheme-ViewBackground{color:"; css += c_vbg; css += ";}";
    css += ".ColorScheme-Accent{color:"; css += c_accent; css += ";}";
    css += "</style>";
    return css;
}

static size_t findCaseInsensitive(const std::string &haystack,
                                  const char *needle,
                                  size_t start_pos = 0U) {
    size_t nlen = std::strlen(needle);
    if (nlen == 0U || start_pos >= haystack.size() || nlen > haystack.size() - start_pos) {
        return std::string::npos;
    }
    for (size_t i = start_pos; i + nlen <= haystack.size(); ++i) {
        size_t j = 0;
        while (j < nlen &&
               std::tolower(static_cast<unsigned char>(haystack[i + j])) ==
               std::tolower(static_cast<unsigned char>(needle[j]))) {
            ++j;
        }
        if (j == nlen) {
            return i;
        }
    }
    return std::string::npos;
}

bool tintSvgBytes(const uint8_t *raw_data,
                  size_t raw_len,
                  const PARAGON_COLOR_SCHEME &scheme,
                  std::string &out_tinted_svg) {
    out_tinted_svg.clear();
    if (!raw_data || raw_len == 0U) {
        return false;
    }

    std::string svg;
    if (isSvgzBuffer(raw_data, raw_len)) {
        if (!inflateSvgzBuffer(raw_data, raw_len, svg)) {
            return false;
        }
    } else {
        if (raw_len > kMaxSvgInflatedBytes) {
            return false;
        }
        svg.assign(reinterpret_cast<const char *>(raw_data), raw_len);
    }

    /* Verify this actually looks like an SVG document */
    size_t svg_open = findCaseInsensitive(svg, "<svg");
    if (svg_open == std::string::npos) {
        return false;
    }
    size_t svg_tag_end = svg.find('>', svg_open);
    if (svg_tag_end == std::string::npos) {
        return false;
    }

    const std::string css_block = buildCurrentColorSchemeCss(scheme);

    /* Case 1: Replace an existing <style ... id="current-color-scheme" ...>...</style> */
    size_t search_pos = 0;
    while (true) {
        size_t st_open = findCaseInsensitive(svg, "<style", search_pos);
        if (st_open == std::string::npos) {
            break;
        }
        size_t st_head_end = svg.find('>', st_open);
        if (st_head_end == std::string::npos) {
            break;
        }
        std::string head = svg.substr(st_open, st_head_end - st_open + 1U);
        if (head.find("current-color-scheme") != std::string::npos) {
            size_t st_close = findCaseInsensitive(svg, "</style>", st_head_end + 1U);
            if (st_close != std::string::npos) {
                out_tinted_svg.reserve(svg.size() + css_block.size());
                out_tinted_svg.append(svg, 0, st_open);
                out_tinted_svg.append(css_block);
                out_tinted_svg.append(svg, st_close + 8U, std::string::npos);
                return true;
            }
        }
        search_pos = st_head_end + 1U;
    }

    /* Case 2: No existing current-color-scheme style block — inject right after <svg ...> */
    out_tinted_svg.reserve(svg.size() + css_block.size());
    out_tinted_svg.append(svg, 0, svg_tag_end + 1U);
    out_tinted_svg.append(css_block);
    out_tinted_svg.append(svg, svg_tag_end + 1U, std::string::npos);
    return true;
}

static std::string normalizeRelPath(const std::string &p) {
    std::string out;
    out.reserve(p.size());
    for (char c : p) {
        if (c == '\\') {
            out.push_back('/');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && out.front() == '/') {
        out.erase(out.begin());
    }
    return out;
}

bool IconAliasTable::parse(const std::string &map_text) {
    aliases.clear();
    size_t pos = 0;
    while (pos < map_text.size()) {
        size_t end = map_text.find('\n', pos);
        if (end == std::string::npos) {
            end = map_text.size();
        }
        std::string line = map_text.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        pos = (end < map_text.size()) ? (end + 1U) : end;

        if (line.empty() || line[0] == '#') {
            continue;
        }
        size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0U || tab + 1U >= line.size()) {
            continue;
        }
        std::string key = normalizeRelPath(line.substr(0, tab));
        std::string val = normalizeRelPath(line.substr(tab + 1U));
        /* Reject path traversal entries */
        if (key.find("..") != std::string::npos || val.find("..") != std::string::npos) {
            continue;
        }
        aliases[key] = val;
    }
    return true;
}

std::string IconAliasTable::resolve(const std::string &rel_path, int max_hops) const {
    std::string cur = normalizeRelPath(rel_path);
    for (int hop = 0; hop < max_hops; ++hop) {
        auto it = aliases.find(cur);
        if (it == aliases.end()) {
            break;
        }
        if (it->second == cur) {
            break;
        }
        cur = it->second;
    }
    return cur;
}

} /* namespace paragon */
