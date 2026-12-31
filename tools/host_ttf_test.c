/* Host unit test for windows/core/ttf_gdi.c (WO-M74.4) */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "apex_ttf_gdi.h"

static uint8_t *read_file(const char *path, uint32_t *out_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_sz = (uint32_t)sz;
    return buf;
}

static void to_utf16(const char *s, uint16_t *out, uint32_t *out_len) {
    uint32_t n = 0;
    while (s[n]) { out[n] = (uint16_t)(uint8_t)s[n]; n++; }
    out[n] = 0;
    *out_len = n;
}

int main(void) {
    uint32_t sz0 = 0, sz1 = 0, sz2 = 0;
    uint8_t *f0 = read_file("assets/fonts/DejaVuSans.ttf", &sz0);
    uint8_t *f1 = read_file("assets/fonts/DejaVuSans-Bold.ttf", &sz1);
    uint8_t *f2 = read_file("assets/fonts/DejaVuSansMono.ttf", &sz2);
    if (!f0 || !f1 || !f2) { fprintf(stderr, "FAIL: missing assets/fonts/*.ttf\n"); return 1; }

    if (!TtfGdiLoadFaceFromMemory(APEX_TTF_FACE_SANS_REGULAR, f0, sz0) ||
        !TtfGdiLoadFaceFromMemory(APEX_TTF_FACE_SANS_BOLD, f1, sz1) ||
        !TtfGdiLoadFaceFromMemory(APEX_TTF_FACE_MONO_REGULAR, f2, sz2)) {
        fprintf(stderr, "FAIL: TtfGdiLoadFaceFromMemory\n");
        return 1;
    }

    /* 1. Verify GetFontData for 'cmap' and 'head' (little-endian Win32 tag) */
    uint32_t tag_head = 'h' | ('e' << 8) | ('a' << 16) | ('d' << 24);
    uint32_t tag_cmap = 'c' | ('m' << 8) | ('a' << 16) | ('p' << 24);
    uint32_t head_sz = TtfGdiGetFontData(0, tag_head, 0, NULL, 0);
    uint32_t cmap_sz = TtfGdiGetFontData(0, tag_cmap, 0, NULL, 0);
    if (head_sz != 54U || cmap_sz < 100U) {
        fprintf(stderr, "FAIL: GetFontData head=%u cmap=%u\n", head_sz, cmap_sz);
        return 1;
    }

    /* 2. Verify GetOutlineTextMetricsW */
    uint32_t otm_sz = TtfGdiFillOutlineTextMetrics(0, 14, 0, NULL);
    uint8_t otm_buf[512];
    uint32_t got = TtfGdiFillOutlineTextMetrics(0, 14, sizeof(otm_buf), otm_buf);
    APEX_GDI_OUTLINETEXTMETRICW *otm = (APEX_GDI_OUTLINETEXTMETRICW *)otm_buf;
    if (otm_sz < sizeof(APEX_GDI_OUTLINETEXTMETRICW) || got != otm_sz || otm->otmEMSquare != 2048U) {
        fprintf(stderr, "FAIL: OTM sz=%u got=%u em=%u\n", otm_sz, got, otm->otmEMSquare);
        return 1;
    }

    /* 3. Verify GetGlyphOutlineW (GGO_GRAY8_BITMAP & GGO_BITMAP) for 'A' */
    APEX_GDI_GLYPHMETRICS gm;
    uint8_t gbuf[4096];
    uint32_t nbytes = TtfGdiGetGlyphOutline(0, 16, 'A', APEX_GGO_GRAY8_BITMAP, &gm, gbuf, sizeof(gbuf));
    if (nbytes == APEX_GDI_ERROR || nbytes == 0U || gm.gmBlackBoxX < 6U || gm.gmBlackBoxY < 8U) {
        fprintf(stderr, "FAIL: GetGlyphOutlineW 'A' nbytes=%u box=%ux%u\n", nbytes, gm.gmBlackBoxX, gm.gmBlackBoxY);
        return 1;
    }
    uint32_t nonzero = 0, maxv = 0;
    for (uint32_t i = 0; i < nbytes; ++i) {
        if (gbuf[i] > 0) nonzero++;
        if (gbuf[i] > maxv) maxv = gbuf[i];
    }
    if (nonzero < 15U || maxv > 64U) {
        fprintf(stderr, "FAIL: 'A' coverage nonzero=%u maxv=%u\n", nonzero, maxv);
        return 1;
    }

    /* 4. Render sample strings into 520x160 PPM for visual verification */
    const int W = 520, H = 160;
    uint32_t *fb = (uint32_t *)malloc((size_t)W * (size_t)H * 4U);
    for (int i = 0; i < W * H; ++i) fb[i] = 0xFF1E2228U;

    const char *lines[4] = {
        "Paragon OS v0.5.4.2 — DejaVu Sans Regular 14px",
        "Appearance  |  Panels  |  Wallpaper  |  System Monitor",
        "DejaVu Sans Bold 16px: Applications  12:34  OK  Cancel",
        "DejaVu Sans Mono 13px: 0x000000018A000000 [BOOT_OK=1]"
    };
    uint32_t faces[4] = { 0, 0, 1, 2 };
    int32_t  sizes[4] = { 14, 13, 16, 13 };
    uint32_t cols[4]  = { 0xFFFFFFFFU, 0xFFE2E8F0U, 0xFF3DAEE9U, 0xFF98F5B1U };
    for (int r = 0; r < 4; ++r) {
        uint16_t u16[128];
        uint32_t ulen = 0;
        to_utf16(lines[r], u16, &ulen);
        TtfGdiDrawTextToBuffer(fb, W, H, FALSE, 0, 0, W, H,
                               16, 16 + r * 34, 0U, faces[r], sizes[r],
                               u16, ulen, FALSE, cols[r], 0U);
    }

    FILE *pf = fopen("/tmp/ttf_test_out.ppm", "wb");
    if (pf) {
        fprintf(pf, "P6\n%d %d\n255\n", W, H);
        for (int i = 0; i < W * H; ++i) {
            uint8_t rgb[3] = { (uint8_t)(fb[i] >> 16), (uint8_t)(fb[i] >> 8), (uint8_t)(fb[i]) };
            fwrite(rgb, 1, 3, pf);
        }
        fclose(pf);
    }

    printf("[HOST_TTF_TEST] PASS: head=%u cmap=%u otm=%u 'A'=%ux%u(nz=%u,max=%u) enum=%u\n",
           head_sz, cmap_sz, otm_sz, gm.gmBlackBoxX, gm.gmBlackBoxY, nonzero, maxv, TtfGdiGetEnumCount());
    free(fb); free(f0); free(f1); free(f2);
    return 0;
}
