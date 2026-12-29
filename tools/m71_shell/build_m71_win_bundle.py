#!/usr/bin/env python3
"""
Paragon OS M71 — Windows Qt 5.15.2 (win64_mingw81) PARAGONSHELL.EXE & 10 Widget Plugin Builder.

Runs on windows-latest with official ICU-free Qt 5.15.2 win64_mingw81 + MinGW 8.1.0:
  1. Builds isolated styles/breeze.dll via tools/m70_qt_style/build_breeze_style.py.
  2. Compiles PARAGONSHELL.EXE (+ 8.3 alias PRGNSHL.EXE) linking Qt5Widgets/Gui/Core,
     panels_config.c, and colors_parser.c.
  3. Runs moc.exe and compiles all 10 core starter IParagonWidget plugin DLLs
     (w_launch, w_taskbr, w_tray, w_clock, w_sysmon, w_net, w_usb, w_quick, w_showdk, w_spacer)
     with pure-return widget_dllmain.cpp.
  4. Emits a deliberately malformed widgets/w_bad.dll fixture for graceful-skip qual testing.
  5. Stages the complete ICU-free Qt 5.15.2 + Breeze + Widgets runtime bundle.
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

WIDGET_PLUGINS = [
    ("w_launch", "app-launcher"),
    ("w_taskbr", "taskbar"),
    ("w_tray",   "system-tray"),
    ("w_clock",  "clock-calendar"),
    ("w_sysmon", "sysmon"),
    ("w_net",    "net-status"),
    ("w_usb",    "usb-eject"),
    ("w_quick",  "quick-launch"),
    ("w_showdk", "show-desktop"),
    ("w_spacer", "spacer"),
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
    ap = argparse.ArgumentParser(description="Build M71 PARAGONSHELL.EXE & 10 widget plugin DLLs")
    ap.add_argument("--breeze-tarball", required=True, help="Path to breeze-5.27.11.tar.xz")
    ap.add_argument("--qt-dir", required=True, help="Path to Qt 5.15.2 mingw81_64 root")
    ap.add_argument("--mingw-dir", required=True, help="Path to MinGW 8.1.0 x64 root")
    ap.add_argument("--out-dir", required=True, help="Output directory")
    args = ap.parse_args()

    qt_dir = Path(args.qt_dir).resolve()
    mingw_dir = Path(args.mingw_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    bundle_dir = out_dir / "bundle"
    for sub in ("platforms", "imageformats", "iconengines", "styles", "widgets"):
        (bundle_dir / sub).mkdir(parents=True, exist_ok=True)

    # 1. Build reproducible isolated breeze.dll (reusing M70 builder)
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

    qt_bin = qt_dir / "bin"
    qt_inc = qt_dir / "include"
    qt_lib = qt_dir / "lib"
    qt_plugins = qt_dir / "plugins"
    mingw_bin = mingw_dir / "bin"
    gcc = mingw_bin / "gcc.exe"
    gxx = mingw_bin / "g++.exe"
    moc = qt_bin / "moc.exe"

    env = os.environ.copy()
    env["PATH"] = f"{mingw_bin};{qt_bin};{env.get('PATH', '')}"

    obj_dir = out_dir / "m71_obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    # 2. Compile clean MIT C11 libraries (panels_config.c + colors_parser.c)
    panels_o = obj_dir / "panels_config.o"
    colors_o = obj_dir / "colors_parser.o"
    apps_o = obj_dir / "apps_registry.o"
    dllmain_o = obj_dir / "widget_dllmain.o"

    run_cmd([
        str(gcc), "-std=c11", "-O2",
        f"-I{REPO_ROOT / 'public' / 'include'}",
        "-c", str(REPO_ROOT / "lib" / "paragon_shell" / "panels_config.c"),
        "-o", str(panels_o),
    ], env=env)
    run_cmd([
        str(gcc), "-std=c11", "-O2",
        f"-I{REPO_ROOT / 'public' / 'include'}",
        "-c", str(REPO_ROOT / "lib" / "paragon_theme" / "colors_parser.c"),
        "-o", str(colors_o),
    ], env=env)
    run_cmd([
        str(gcc), "-std=c11", "-O2",
        f"-I{REPO_ROOT / 'public' / 'include'}",
        "-c", str(REPO_ROOT / "lib" / "paragon_shell" / "apps_registry.c"),
        "-o", str(apps_o),
    ], env=env)
    run_cmd([
        str(gxx), "-std=c++17", "-O2",
        "-c", str(REPO_ROOT / "apps" / "paragonshell" / "widgets" / "widget_dllmain.cpp"),
        "-o", str(dllmain_o),
    ], env=env)

    qt_inc_flags = [
        f"-I{REPO_ROOT / 'public' / 'include'}",
        f"-I{qt_inc}",
        f"-I{qt_inc / 'QtCore'}",
        f"-I{qt_inc / 'QtGui'}",
        f"-I{qt_inc / 'QtWidgets'}",
    ]
    qt_defines = [
        "-DQT_NO_DEBUG",
        "-DQT_WIDGETS_LIB",
        "-DQT_GUI_LIB",
        "-DQT_CORE_LIB",
    ]

    # 3. Compile PARAGONSHELL.EXE (+ 8.3 alias PRGNSHL.EXE)
    shell_exe = bundle_dir / "PARAGONSHELL.EXE"
    run_cmd([
        str(gxx),
        "-std=c++17",
        "-O2",
        *qt_defines,
        "-Wl,--no-insert-timestamp",
        *qt_inc_flags,
        str(REPO_ROOT / "apps" / "paragonshell" / "paragonshell_main.cpp"),
        str(panels_o),
        str(colors_o),
        f"-L{qt_lib}",
        "-lQt5Widgets",
        "-lQt5Gui",
        "-lQt5Core",
        "-luser32",
        "-o", str(shell_exe),
    ], env=env)
    shutil.copy2(shell_exe, bundle_dir / "PRGNSHL.EXE")

    # 4. Run moc & compile all 10 core starter widget plugin DLLs
    widget_src_dir = REPO_ROOT / "apps" / "paragonshell" / "widgets"
    for stem, widget_id in WIDGET_PLUGINS:
        src = widget_src_dir / f"{stem}.cpp"
        moc_out = obj_dir / f"{stem}.moc"
        dll_out = bundle_dir / "widgets" / f"{stem}.dll"

        run_cmd([
            str(moc),
            *qt_defines,
            "-DQT_PLUGIN",
            *qt_inc_flags,
            str(src),
            "-o", str(moc_out),
        ], env=env)

        run_cmd([
            str(gxx),
            "-std=c++17",
            "-O2",
            "-shared",
            *qt_defines,
            "-DQT_PLUGIN",
            "-Wl,--no-insert-timestamp",
            f"-I{obj_dir}",
            *qt_inc_flags,
            str(src),
            str(dllmain_o),
            *([str(apps_o)] if stem in ("w_launch", "w_quick") else []),
            f"-L{qt_lib}",
            "-lQt5Widgets",
            "-lQt5Gui",
            "-lQt5Core",
            "-luser32",
            "-lgdi32",
            "-lkernel32",
            "-o", str(dll_out),
        ], env=env)
        print(f"[M71_WIDGET] BUILT {dll_out.name} ({widget_id}, {dll_out.stat().st_size} bytes)")

    # 5. Emit deliberately malformed w_bad.dll fixture (for qual graceful-skip verification)
    bad_dll = bundle_dir / "widgets" / "w_bad.dll"
    bad_dll.write_bytes(b"PARAGON_M71_MALFORMED_PLUGIN_FIXTURE_NOT_A_PE_FILE\x00" * 8)

    # 6. Stage ICU-free Qt 5.15.2 + MinGW runtime DLLs, plugins, .colors, and panels.default.json
    for dll in ("Qt5Core.dll", "Qt5Gui.dll", "Qt5Widgets.dll", "Qt5Svg.dll"):
        shutil.copy2(qt_bin / dll, bundle_dir / dll)
    for dll in ("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"):
        shutil.copy2(mingw_bin / dll, bundle_dir / dll)
    shutil.copy2(qt_plugins / "platforms" / "qwindows.dll", bundle_dir / "platforms" / "qwindows.dll")
    shutil.copy2(qt_plugins / "imageformats" / "qsvg.dll", bundle_dir / "imageformats" / "qsvg.dll")
    shutil.copy2(qt_plugins / "iconengines" / "qsvgicon.dll", bundle_dir / "iconengines" / "qsvgicon.dll")

    for cf in ("BreezeLight.colors", "BreezeDark.colors"):
        shutil.copy2(REPO_ROOT / "assets" / "themes" / "colors" / cf, bundle_dir / cf)
    shutil.copy2(REPO_ROOT / "assets" / "config" / "panels.default.json", bundle_dir / "panels.default.json")
    shutil.copy2(REPO_ROOT / "assets" / "config" / "apps.json", bundle_dir / "apps.json")

    # 7. Write bundle manifest
    files = {}
    for p in sorted(bundle_dir.rglob("*")):
        if p.is_file():
            rel = p.relative_to(bundle_dir).as_posix()
            files[rel] = {"bytes": p.stat().st_size, "sha256": sha256_file(p)}

    manifest = {
        "milestone": "M71",
        "qt_version": "5.15.2",
        "widget_count": len(WIDGET_PLUGINS),
        "widgets": [{"dll": f"{s}.dll", "widget_id": wid} for s, wid in WIDGET_PLUGINS],
        "bundle_files": files,
    }
    (out_dir / "m71_win_bundle_manifest.json").write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )
    print(f"[M71_WIN_BUNDLE] PASS staged {len(files)} files into {bundle_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
