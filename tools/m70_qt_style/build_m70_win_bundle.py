#!/usr/bin/env python3
"""
Paragon OS M70 — Windows Qt 5.15.2 (win64_mingw81) Styling Runtime & Breeze Builder.

Runs on windows-latest with official ICU-free Qt 5.15.2 win64_mingw81 + MinGW 8.1.0:
  1. Builds isolated styles/breeze.dll via build_breeze_style.py (Build 1 == Build 2 SHA-256)
     and generates m70-breeze-5.27.11-corresponding-source.tar.gz.
  2. Compiles M70BREEZE.EXE linking Qt5Core/Gui/Widgets/Svg, colors_parser.c,
     svg_tint.cpp, and pinned third_party/zlib inflate sources.
  3. Stages the complete ICU-free Qt 5.15.2 + Qt5Svg + Breeze runtime closure:
     - M70BREEZE.EXE
     - Qt5Core.dll, Qt5Gui.dll, Qt5Widgets.dll, Qt5Svg.dll
     - libgcc_s_seh-1.dll, libstdc++-6.dll, libwinpthread-1.dll
     - platforms/qwindows.dll
     - imageformats/qsvg.dll
     - iconengines/qsvgicon.dll
     - styles/breeze.dll
     - BreezeLight.colors, BreezeDark.colors
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

REPO_ROOT = Path(__file__).resolve().parents[2]

ZLIB_INFLATE_SRCS = [
    "adler32.c",
    "crc32.c",
    "inffast.c",
    "inflate.c",
    "inftrees.c",
    "zutil.c",
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd: list[str], env: dict[str, str] | None = None) -> str:
    res = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}\n{res.stdout}")
    return res.stdout


def main() -> int:
    ap = argparse.ArgumentParser(description="Build M70 Qt5Svg + Breeze Windows runtime bundle")
    ap.add_argument("--breeze-tarball", required=True, help="Path to breeze-5.27.11.tar.xz")
    ap.add_argument("--zlib-dir", required=True, help="Path to verified third_party/zlib directory")
    ap.add_argument("--qt-dir", required=True, help="Path to Qt 5.15.2 mingw81_64 root")
    ap.add_argument("--mingw-dir", required=True, help="Path to MinGW 8.1.0 x64 root")
    ap.add_argument("--out-dir", required=True, help="Output directory")
    args = ap.parse_args()

    qt_dir = Path(args.qt_dir).resolve()
    mingw_dir = Path(args.mingw_dir).resolve()
    zlib_dir = Path(args.zlib_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    bundle_dir = out_dir / "bundle"
    for sub in ("platforms", "imageformats", "iconengines", "styles"):
        (bundle_dir / sub).mkdir(parents=True, exist_ok=True)

    # 1. Build reproducible isolated breeze.dll (Build 1 == Build 2)
    breeze_out = out_dir / "breeze_build"
    run_cmd([
        sys.executable,
        "-B",
        str(REPO_ROOT / "tools" / "m70_qt_style" / "build_breeze_style.py"),
        "--tarball", str(Path(args.breeze_tarball).resolve()),
        "--qt-dir", str(qt_dir),
        "--mingw-dir", str(mingw_dir),
        "--out-dir", str(breeze_out),
    ])
    shutil.copy2(breeze_out / "styles" / "breeze.dll", bundle_dir / "styles" / "breeze.dll")

    # 2. Compile M70BREEZE.EXE
    qt_bin = qt_dir / "bin"
    qt_inc = qt_dir / "include"
    qt_lib = qt_dir / "lib"
    qt_plugins = qt_dir / "plugins"
    mingw_bin = mingw_dir / "bin"
    gcc = mingw_bin / "gcc.exe"
    gxx = mingw_bin / "g++.exe"
    env = os.environ.copy()
    env["PATH"] = f"{mingw_bin};{qt_bin};{env.get('PATH', '')}"

    obj_dir = out_dir / "m70_app_obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    c_objs: list[Path] = []
    # Compile colors_parser.c
    colors_o = obj_dir / "colors_parser.o"
    run_cmd([
        str(gcc), "-std=c11", "-O2",
        f"-I{REPO_ROOT / 'public' / 'include'}",
        "-c", str(REPO_ROOT / "lib" / "paragon_theme" / "colors_parser.c"),
        "-o", str(colors_o),
    ], env=env)
    c_objs.append(colors_o)

    # Compile pinned zlib inflate C files
    for zc in ZLIB_INFLATE_SRCS:
        zo = obj_dir / f"zlib_{zc}.o"
        run_cmd([
            str(gcc), "-O2", f"-I{zlib_dir}",
            "-c", str(zlib_dir / zc),
            "-o", str(zo),
        ], env=env)
        c_objs.append(zo)

    exe_path = bundle_dir / "M70BREEZE.EXE"
    run_cmd([
        str(gxx),
        "-std=c++17",
        "-O2",
        "-DQT_NO_DEBUG",
        "-DQT_WIDGETS_LIB",
        "-DQT_GUI_LIB",
        "-DQT_CORE_LIB",
        "-DQT_SVG_LIB",
        "-Wl,--no-insert-timestamp",
        f"-I{REPO_ROOT / 'public' / 'include'}",
        f"-I{zlib_dir}",
        f"-I{qt_inc}",
        f"-I{qt_inc / 'QtCore'}",
        f"-I{qt_inc / 'QtGui'}",
        f"-I{qt_inc / 'QtWidgets'}",
        f"-I{qt_inc / 'QtSvg'}",
        str(REPO_ROOT / "tools" / "m70_qt_style" / "m70_breeze_svg_test.cpp"),
        str(REPO_ROOT / "lib" / "paragon_theme" / "svg_tint.cpp"),
    ] + [str(o) for o in c_objs] + [
        f"-L{qt_lib}",
        "-lQt5Svg",
        "-lQt5Widgets",
        "-lQt5Gui",
        "-lQt5Core",
        "-o", str(exe_path),
    ], env=env)

    # 3. Stage ICU-free Qt 5.15.2 + Qt5Svg + MinGW runtime DLLs & plugins
    for dll in ("Qt5Core.dll", "Qt5Gui.dll", "Qt5Widgets.dll", "Qt5Svg.dll"):
        shutil.copy2(qt_bin / dll, bundle_dir / dll)
    for dll in ("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"):
        shutil.copy2(mingw_bin / dll, bundle_dir / dll)
    shutil.copy2(qt_plugins / "platforms" / "qwindows.dll", bundle_dir / "platforms" / "qwindows.dll")
    shutil.copy2(qt_plugins / "imageformats" / "qsvg.dll", bundle_dir / "imageformats" / "qsvg.dll")
    shutil.copy2(qt_plugins / "iconengines" / "qsvgicon.dll", bundle_dir / "iconengines" / "qsvgicon.dll")

    # Stage built-in .colors schemes
    for cf in ("BreezeLight.colors", "BreezeDark.colors"):
        shutil.copy2(REPO_ROOT / "assets" / "themes" / "colors" / cf, bundle_dir / cf)

    # 4. Write bundle manifest
    files = {}
    for p in sorted(bundle_dir.rglob("*")):
        if p.is_file():
            rel = p.relative_to(bundle_dir).as_posix()
            files[rel] = {"bytes": p.stat().st_size, "sha256": sha256_file(p)}

    manifest = {
        "milestone": "M70",
        "qt_version": "5.15.2",
        "breeze_manifest": json.loads((breeze_out / "m70_breeze_build_manifest.json").read_text(encoding="utf-8")),
        "bundle_files": files,
    }
    (out_dir / "m70_win_bundle_manifest.json").write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )
    print(f"[M70_WIN_BUNDLE] PASS staged {len(files)} files into {bundle_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
