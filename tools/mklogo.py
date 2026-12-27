#!/usr/bin/env python3
"""Deterministic Paragon OS glossy P-monogram logo generator (M68.3).

Generates:
  - public/include/apex_installer_logo.h
  - base/setup/installer_logo.c

Produces both the 128x128 2-bit RLE installer emblem (for Ring 0 gui_installer.c
and M42/M68 self-tests) and a compact 32x32 ARGB transparent glossy P monogram
icon (for alpha-blended headers in gui_installer.c and Ring 3 OOBE.EXE).
"""
from __future__ import annotations

import math
import sys
from pathlib import Path

WIDTH = 128
HEIGHT = 128

# 4-color Paragon OS glossy P monogram palette (0x00RRGGBB)
PALETTE = [
    0x000F172A,  # 0: Deep Slate background
    0x001D4ED8,  # 1: Royal Paragon Blue badge body
    0x0038BDF8,  # 2: Glossy Cyan highlight bevel
    0x00F8FAFC,  # 3: Crisp White P monogram
]


def _inside_rounded_rect(x: float, y: float, x0: float, y0: float, x1: float, y1: float, r: float) -> bool:
    if x < x0 or x > x1 or y < y0 or y > y1:
        return False
    cx = max(x0 + r, min(x1 - r, x))
    cy = max(y0 + r, min(y1 - r, y))
    dx = x - cx
    dy = y - cy
    return (dx * dx + dy * dy) <= (r * r)


def _inside_p_monogram(nx: float, ny: float) -> bool:
    """Normalized [-1, 1] geometric Paragon 'P' monogram."""
    # Vertical stem on the left
    if -0.44 <= nx <= -0.16 and -0.58 <= ny <= 0.60:
        return True
    # Upper horizontal connector bar
    if -0.44 <= nx <= 0.14 and -0.58 <= ny <= -0.34:
        return True
    # Mid horizontal connector bar
    if -0.44 <= nx <= 0.14 and -0.06 <= ny <= 0.16:
        return True
    # Semicircular bowl on the right centered at (0.12, -0.21)
    dx = nx - 0.12
    dy = ny - (-0.21)
    dist = math.hypot(dx, dy)
    if nx >= 0.08 and 0.14 <= dist <= 0.37:
        return True
    return False


def rasterize_128() -> list[int]:
    pixels: list[int] = []
    for y in range(HEIGHT):
        ny = (y + 0.5) / (HEIGHT * 0.5) - 1.0
        for x in range(WIDTH):
            nx = (x + 0.5) / (WIDTH * 0.5) - 1.0
            if not _inside_rounded_rect(x, y, 8.0, 8.0, 120.0, 120.0, 24.0):
                pixels.append(0)
                continue
            # Outer glossy cyan rim
            if not _inside_rounded_rect(x, y, 13.0, 13.0, 115.0, 115.0, 20.0):
                pixels.append(2)
                continue
            if _inside_p_monogram(nx, ny):
                pixels.append(3)
                continue
            # Subtle diagonal gloss sheen across upper-left quadrant
            if (nx + ny) < -0.55 and (nx + ny) > -0.82:
                pixels.append(2)
            else:
                pixels.append(1)
    return pixels


def encode_rle(pixels: list[int]) -> list[int]:
    rle: list[int] = []
    i = 0
    n = len(pixels)
    while i < n:
        c = pixels[i] & 3
        run = 1
        while (i + run) < n and pixels[i + run] == c and run < 64:
            run += 1
        rle.append((c << 6) | (run - 1))
        i += run
    return rle


def fnv1a_32(data: list[int]) -> int:
    h = 2166136261
    for b in data:
        h ^= b & 0xFF
        h = (h * 16777619) & 0xFFFFFFFF
    return h


def rasterize_argb_32() -> list[int]:
    """32x32 transparent ARGB glossy Paragon P monogram."""
    out: list[int] = []
    for y in range(32):
        ny = (y + 0.5) / 16.0 - 1.0
        for x in range(32):
            nx = (x + 0.5) / 16.0 - 1.0
            if not _inside_rounded_rect(x, y, 1.5, 1.5, 30.5, 30.5, 6.5):
                out.append(0x00000000)
                continue
            if _inside_p_monogram(nx, ny):
                out.append(0xFFF8FAFC)
                continue
            if not _inside_rounded_rect(x, y, 3.0, 3.0, 29.0, 29.0, 5.2):
                out.append(0xFF38BDF8)
                continue
            # Vertical blue-to-indigo gradient with top gloss highlight
            t = max(0.0, min(1.0, (ny + 1.0) * 0.5))
            r = int(37 * (1.0 - t) + 23 * t)
            g = int(99 * (1.0 - t) + 55 * t)
            b = int(235 * (1.0 - t) + 168 * t)
            if (nx + ny) < -0.50:
                r = min(255, r + 40)
                g = min(255, g + 70)
                b = min(255, b + 20)
            out.append(0xFF000000 | (r << 16) | (g << 8) | b)
    return out


def format_u8_array(data: list[int], per_line: int = 12) -> str:
    lines: list[str] = []
    for i in range(0, len(data), per_line):
        chunk = ", ".join(f"0x{b:02X}U" for b in data[i : i + per_line])
        lines.append(f"    {chunk}")
    return ",\n".join(lines)


def format_u32_array(data: list[int], per_line: int = 8) -> str:
    lines: list[str] = []
    for i in range(0, len(data), per_line):
        chunk = ", ".join(f"0x{v:08X}U" for v in data[i : i + per_line])
        lines.append(f"    {chunk}")
    return ",\n".join(lines)


def generate(repo_root: Path) -> tuple[int, int]:
    pixels = rasterize_128()
    rle = encode_rle(pixels)
    checksum = fnv1a_32(rle)
    argb32 = rasterize_argb_32()

    hdr_path = repo_root / "public" / "include" / "apex_installer_logo.h"
    src_path = repo_root / "base" / "setup" / "installer_logo.c"

    hdr = f"""#ifndef APEX_INSTALLER_LOGO_H
#define APEX_INSTALLER_LOGO_H

#include "apex_types.h"

/* ============================================================================
 * Paragon OS Official Glossy P-Monogram Installer & OOBE Logo Asset
 * Deterministically generated by tools/mklogo.py (128x128 2-bit RLE + 32x32 ARGB).
 * ============================================================================ */

#define APEX_INSTALLER_LOGO_WIDTH   {WIDTH}U
#define APEX_INSTALLER_LOGO_HEIGHT  {HEIGHT}U
#define APEX_INSTALLER_LOGO_RLE_LEN {len(rle)}U
#define APEX_INSTALLER_LOGO_FNV1A   0x{checksum:08X}U

#define PARAGON_LOGO_ICON_W         32U
#define PARAGON_LOGO_ICON_H         32U

extern const uint32_t g_ApexInstallerLogoPalette[4];
extern const uint8_t  g_ApexInstallerLogoRle[APEX_INSTALLER_LOGO_RLE_LEN];
extern const uint32_t g_ParagonLogo32Argb[PARAGON_LOGO_ICON_W * PARAGON_LOGO_ICON_H];

typedef void (*APEX_LOGO_PLOT_FN)(void *ctx, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t rgb);

uint32_t ApexInstallerLogoChecksum(void);
uint32_t ApexInstallerLogoRender(int32_t dst_x, int32_t dst_y, uint32_t scale,
                                 APEX_LOGO_PLOT_FN plot_fn, void *ctx);

#endif /* APEX_INSTALLER_LOGO_H */
"""

    src = f"""#include "apex_installer_logo.h"

const uint32_t g_ApexInstallerLogoPalette[4] = {{
    0x{PALETTE[0]:08X}U, /* Paragon Deep Slate */
    0x{PALETTE[1]:08X}U, /* Paragon Royal Blue */
    0x{PALETTE[2]:08X}U, /* Paragon Glossy Cyan Highlight */
    0x{PALETTE[3]:08X}U  /* Paragon Crisp White P Monogram */
}};

const uint8_t g_ApexInstallerLogoRle[APEX_INSTALLER_LOGO_RLE_LEN] = {{
{format_u8_array(rle)}
}};

const uint32_t g_ParagonLogo32Argb[PARAGON_LOGO_ICON_W * PARAGON_LOGO_ICON_H] = {{
{format_u32_array(argb32)}
}};

uint32_t ApexInstallerLogoChecksum(void) {{
    uint32_t h = 2166136261U;
    for (uint32_t i = 0U; i < APEX_INSTALLER_LOGO_RLE_LEN; ++i) {{
        h ^= (uint32_t)g_ApexInstallerLogoRle[i];
        h *= 16777619U;
    }}
    return h;
}}

uint32_t ApexInstallerLogoRender(int32_t dst_x, int32_t dst_y, uint32_t scale,
                                 APEX_LOGO_PLOT_FN plot_fn, void *ctx) {{
    if (!plot_fn) return 0U;
    if (scale == 0U) scale = 1U;
    uint32_t px_idx = 0U;
    const uint32_t total = APEX_INSTALLER_LOGO_WIDTH * APEX_INSTALLER_LOGO_HEIGHT;
    for (uint32_t i = 0U; i < APEX_INSTALLER_LOGO_RLE_LEN && px_idx < total; ++i) {{
        uint8_t tok = g_ApexInstallerLogoRle[i];
        uint32_t rgb = g_ApexInstallerLogoPalette[(tok >> 6) & 3U];
        uint32_t rem = (uint32_t)(tok & 0x3FU) + 1U;
        while (rem > 0U && px_idx < total) {{
            uint32_t row = px_idx / APEX_INSTALLER_LOGO_WIDTH;
            uint32_t col = px_idx % APEX_INSTALLER_LOGO_WIDTH;
            uint32_t span = APEX_INSTALLER_LOGO_WIDTH - col;
            if (rem < span) span = rem;
            plot_fn(ctx,
                    dst_x + (int32_t)(col * scale),
                    dst_y + (int32_t)(row * scale),
                    span * scale,
                    scale,
                    rgb);
            px_idx += span;
            rem    -= span;
        }}
    }}
    return px_idx;
}}
"""

    hdr_path.write_text(hdr, encoding="utf-8")
    src_path.write_text(src, encoding="utf-8")
    return len(rle), checksum


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    rle_len, checksum = generate(repo_root)
    print(f"[MKLOGO] Generated Paragon OS P-monogram: rle_len={rle_len} fnv1a=0x{checksum:08X}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
