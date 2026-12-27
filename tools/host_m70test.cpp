/*
 * Paragon OS — M70 Host ASan+UBSan Unit Test
 * Verifies:
 *   1. Standalone .colors parser (all 5 KColorScheme groups + Complementary +
 *      [WM] + [ColorEffects:Inactive/Disabled] dimming + paragon-deco override
 *      + malformed INI resilience).
 *   2. .svg / .svgz (zlib gzip) decompression + CSS current-color-scheme
 *      replacement and fresh injection + bomb/corrupt guards.
 *   3. FAT32 symlink aliases.map parsing, resolution, cycle & traversal guards.
 */

#include "paragon_colors.h"
#include "paragon_svg_tint.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <zlib.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        if (cond) {                                                        \
            g_pass++;                                                      \
        } else {                                                           \
            g_fail++;                                                      \
            std::fprintf(stderr, "[M70_TEST] FAIL (%s:%d): %s\n",          \
                         __FILE__, __LINE__, (msg));                       \
        }                                                                  \
    } while (0)

static std::string readFileText(const char *path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return {};
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

static std::vector<uint8_t> gzipCompress(const std::string &src) {
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    if (deflateInit2(&zs, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        return {};
    }
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(src.data()));
    zs.avail_in = static_cast<uInt>(src.size());
    std::vector<uint8_t> out;
    uint8_t buf[4096];
    int ret = Z_OK;
    while (ret == Z_OK) {
        zs.next_out = buf;
        zs.avail_out = sizeof(buf);
        ret = deflate(&zs, Z_FINISH);
        size_t have = sizeof(buf) - zs.avail_out;
        out.insert(out.end(), buf, buf + have);
    }
    deflateEnd(&zs);
    return out;
}

static void testColorsParser() {
    std::string light_ini = readFileText("assets/themes/colors/BreezeLight.colors");
    std::string dark_ini  = readFileText("assets/themes/colors/BreezeDark.colors");
    CHECK(!light_ini.empty(), "Read BreezeLight.colors");
    CHECK(!dark_ini.empty(), "Read BreezeDark.colors");

    PARAGON_COLOR_SCHEME light{}, dark{};
    CHECK(ParagonColorsParseIni(light_ini.data(), light_ini.size(), &light) == 0,
          "Parse BreezeLight.colors");
    CHECK(ParagonColorsParseIni(dark_ini.data(), dark_ini.size(), &dark) == 0,
          "Parse BreezeDark.colors");

    CHECK(std::strcmp(light.name, "Breeze Light") == 0, "Light name");
    CHECK(light.is_dark == 0, "Light is_dark == 0");
    CHECK(light.groups[PARAGON_CG_VIEW].background_normal == ParagonRgb(255, 255, 255), "Light View bg");
    CHECK(light.groups[PARAGON_CG_WINDOW].background_normal == ParagonRgb(239, 240, 241), "Light Window bg");
    CHECK(light.groups[PARAGON_CG_BUTTON].background_normal == ParagonRgb(252, 252, 252), "Light Button bg");
    CHECK(light.groups[PARAGON_CG_SELECTION].background_normal == ParagonRgb(61, 174, 233), "Light Selection bg");
    CHECK(light.groups[PARAGON_CG_TOOLTIP].background_normal == ParagonRgb(247, 247, 247), "Light Tooltip bg");
    CHECK(light.groups[PARAGON_CG_COMPLEMENTARY].background_normal == ParagonRgb(42, 46, 50), "Light Complementary bg");
    CHECK(light.wm.active_background == ParagonRgb(227, 229, 231), "Light WM activeBackground");
    CHECK(light.wm.active_foreground == ParagonRgb(35, 38, 41), "Light WM activeForeground");

    CHECK(std::strcmp(dark.name, "Breeze Dark") == 0, "Dark name");
    CHECK(dark.is_dark == 1, "Dark is_dark == 1");
    CHECK(dark.groups[PARAGON_CG_VIEW].background_normal == ParagonRgb(27, 30, 32), "Dark View bg");
    CHECK(dark.groups[PARAGON_CG_WINDOW].background_normal == ParagonRgb(42, 46, 50), "Dark Window bg");
    CHECK(dark.groups[PARAGON_CG_WINDOW].foreground_normal == ParagonRgb(252, 252, 252), "Dark Window fg");
    CHECK(dark.groups[PARAGON_CG_BUTTON].background_normal == ParagonRgb(49, 54, 59), "Dark Button bg");
    CHECK(dark.groups[PARAGON_CG_SELECTION].background_normal == ParagonRgb(61, 174, 233), "Dark Selection bg");
    CHECK(dark.groups[PARAGON_CG_TOOLTIP].background_normal == ParagonRgb(49, 54, 59), "Dark Tooltip bg");
    CHECK(dark.wm.active_background == ParagonRgb(49, 54, 59), "Dark WM activeBackground");
    CHECK(dark.wm.inactive_foreground == ParagonRgb(161, 169, 177), "Dark WM inactiveForeground");

    /* Disabled & inactive dimming effects */
    uint32_t dimmed = ParagonColorsApplyEffects(
        dark.groups[PARAGON_CG_WINDOW].foreground_normal,
        dark.groups[PARAGON_CG_WINDOW].background_normal,
        &dark.disabled_effects, 1);
    CHECK(dimmed != dark.groups[PARAGON_CG_WINDOW].foreground_normal, "Disabled effect dims fg");
    CHECK(((dimmed >> 16) & 0xFFU) < 200U, "Disabled dark fg luminance reduced");

    /* paragon-deco override derivation */
    PARAGON_DECO_COLOR_OVERRIDE ov{};
    ParagonColorsToDecoOverride(&dark, &ov);
    CHECK(ov.active_titlebar_bg == ParagonRgb(49, 54, 59), "Deco override active titlebar bg");
    CHECK(ov.active_titlebar_fg == ParagonRgb(252, 252, 252), "Deco override active titlebar fg");
    CHECK(ov.accent_color == ParagonRgb(61, 174, 233), "Deco override accent");
    CHECK(ov.close_hover_bg == ParagonRgb(218, 68, 83), "Deco override close hover");

    /* Malformed INI resilience */
    PARAGON_COLOR_SCHEME bad{};
    CHECK(ParagonColorsParseIni(nullptr, 0, &bad) < 0, "Reject null INI");
    CHECK(ParagonColorsParseIni("not an ini file at all\n", 23, &bad) < 0, "Reject zero-section INI");
    const char *noisy =
        "\xEF\xBB\xBF# comment\r\n"
        "[BrokenHeader\r\n"
        "[Colors:Header][Inactive]\r\n"
        "BackgroundNormal=1,2,3\r\n"
        "[Colors:Window]\r\n"
        "BackgroundNormal=10,20,30\r\n"
        "ForegroundNormal=not,a,color\r\n"
        "ForegroundPositive=#112233\r\n"
        "KeyWithoutEquals\r\n";
    CHECK(ParagonColorsParseIni(noisy, std::strlen(noisy), &bad) == 0, "Tolerate noisy INI with valid section");
    CHECK(bad.groups[PARAGON_CG_WINDOW].background_normal == ParagonRgb(10, 20, 30), "Parsed valid triplet");
    CHECK(bad.groups[PARAGON_CG_WINDOW].foreground_normal == ParagonRgb(35, 38, 41), "Kept default on bad triplet");
    CHECK(bad.groups[PARAGON_CG_WINDOW].foreground_positive == ParagonRgb(0x11, 0x22, 0x33), "Parsed #RRGGBB");
}

static void testSvgTinting() {
    PARAGON_COLOR_SCHEME light{}, dark{};
    ParagonColorsInitLight(&light);
    ParagonColorsInitDark(&dark);

    /* Case 1: Breeze SVG with existing <style id="current-color-scheme"> */
    const std::string breeze_svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 22 22\">"
        "<defs><style type=\"text/css\" id=\"current-color-scheme\">"
        ".ColorScheme-Text{color:#000000;}"
        "</style></defs>"
        "<path d=\"M3 3h16v16H3z\" class=\"ColorScheme-Text\" fill=\"currentColor\"/>"
        "</svg>";

    std::string out_light, out_dark;
    CHECK(paragon::tintSvgBytes(reinterpret_cast<const uint8_t *>(breeze_svg.data()),
                                breeze_svg.size(), light, out_light),
          "Tint plain Breeze SVG (Light)");
    CHECK(paragon::tintSvgBytes(reinterpret_cast<const uint8_t *>(breeze_svg.data()),
                                breeze_svg.size(), dark, out_dark),
          "Tint plain Breeze SVG (Dark)");

    CHECK(out_light.find(".ColorScheme-Text{color:#232629;}") != std::string::npos,
          "Light CSS ColorScheme-Text injected");
    CHECK(out_light.find("#000000") == std::string::npos,
          "Old black style replaced");
    CHECK(out_dark.find(".ColorScheme-Text{color:#fcfcfc;}") != std::string::npos,
          "Dark CSS ColorScheme-Text injected");
    CHECK(out_dark.find(".ColorScheme-Highlight{color:#3daee9;}") != std::string::npos,
          "Dark CSS ColorScheme-Highlight injected");
    CHECK(out_dark.find(".ColorScheme-PositiveText{color:#27ae60;}") != std::string::npos,
          "Dark CSS ColorScheme-PositiveText injected");
    CHECK(out_dark.find(".ColorScheme-NeutralText{color:#f67400;}") != std::string::npos,
          "Dark CSS ColorScheme-NeutralText injected");
    CHECK(out_dark.find(".ColorScheme-NegativeText{color:#da4453;}") != std::string::npos,
          "Dark CSS ColorScheme-NegativeText injected");

    /* Case 2: .svgz (gzip-compressed) without existing <style> tag */
    const std::string bare_svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 32 32\">"
        "<circle cx=\"16\" cy=\"16\" r=\"10\" class=\"ColorScheme-Highlight\" fill=\"currentColor\"/>"
        "</svg>";
    std::vector<uint8_t> svgz = gzipCompress(bare_svg);
    CHECK(paragon::isSvgzBuffer(svgz.data(), svgz.size()), "Detect gzip magic in .svgz");

    std::string out_svgz;
    CHECK(paragon::tintSvgBytes(svgz.data(), svgz.size(), dark, out_svgz),
          "Inflate and tint .svgz");
    CHECK(out_svgz.find("<style id=\"current-color-scheme\"") != std::string::npos,
          "Injected style block into bare .svgz");
    CHECK(out_svgz.find("<circle cx=\"16\"") != std::string::npos,
          "Preserved SVG geometry");

    /* Case 3: Corrupt .svgz and decompression bomb rejection */
    const uint8_t corrupt[8] = {0x1F, 0x8B, 0x08, 0x00, 0xFF, 0xFF, 0xAA, 0xBB};
    std::string dummy;
    CHECK(!paragon::tintSvgBytes(corrupt, sizeof(corrupt), light, dummy),
          "Reject corrupt .svgz");
    std::string big(8192, 'A');
    std::vector<uint8_t> big_gz = gzipCompress(big);
    CHECK(!paragon::inflateSvgzBuffer(big_gz.data(), big_gz.size(), dummy, 1024),
          "Reject .svgz exceeding max_out_bytes");
}

static void testAliasTable() {
    const std::string map =
        "# FAT32 flattened icon aliases\n"
        "actions/22/edit-copy.svg\tactions/22/document-duplicate.svg\n"
        "actions/22/copy-link.svg\tactions/22/edit-copy.svg\n"
        "loop/a.svg\tloop/b.svg\n"
        "loop/b.svg\tloop/a.svg\n"
        "../escape.svg\tactions/22/ok.svg\n"
        "actions/22/bad.svg\t../../etc/passwd\n";

    paragon::IconAliasTable tbl;
    CHECK(tbl.parse(map), "Parse aliases.map");
    CHECK(tbl.resolve("actions/22/edit-copy.svg") == "actions/22/document-duplicate.svg",
          "Single-hop alias resolve");
    CHECK(tbl.resolve("actions\\22\\copy-link.svg") == "actions/22/document-duplicate.svg",
          "Multi-hop + backslash normalize resolve");
    CHECK(tbl.resolve("actions/22/real.svg") == "actions/22/real.svg",
          "Unaliased path unchanged");
    CHECK(!tbl.resolve("loop/a.svg").empty(), "Cycle terminates cleanly");
    CHECK(tbl.aliases.find("../escape.svg") == tbl.aliases.end(), "Traversal key rejected");
    CHECK(tbl.aliases.find("actions/22/bad.svg") == tbl.aliases.end(), "Traversal target rejected");
}

int main() {
    testColorsParser();
    testSvgTinting();
    testAliasTable();

    std::printf("[M70_TEST] Passed: %d, Failed: %d\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
