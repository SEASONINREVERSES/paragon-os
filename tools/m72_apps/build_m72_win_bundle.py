#!/usr/bin/env python3
"""
Paragon OS M72 (WO-M72 Rev 2) — Windows Qt 5.15.2 (win64_mingw81) Builder:
  - PARAGONSET.EXE (+ 8.3 alias PRGNSET.EXE) with archive_importer.c + xz_decode.c + static zlib
  - PRGNMON.EXE (Split-Pane Qt Telemetry Terminal)
  - PARAGONSHELL.EXE (+ 8.3 alias PRGNSHL.EXE) + all 10 IParagonWidget DLLs (with apps.json)
  - Isolated styles/breeze.dll + ICU-free Qt5 runtime + MIT wallpapers + apps.json + THEMEPK.ZIP fixture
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
    ap = argparse.ArgumentParser(description="Build M72 PARAGONSET.EXE, PRGNMON.EXE & PARAGONSHELL.EXE bundle")
    ap.add_argument("--breeze-tarball", required=True, help="Path to breeze-5.27.11.tar.xz")
    ap.add_argument("--kvantum-tarball", default="", help="Optional path to Kvantum-1.1.9.tar.gz (WO-M75)")
    ap.add_argument("--zlib-dir", required=True, help="Path to verified zlib-1.3.2 source directory")
    ap.add_argument("--qt-dir", required=True, help="Path to Qt 5.15.2 mingw81_64 root")
    ap.add_argument("--mingw-dir", required=True, help="Path to MinGW 8.1.0 x64 root")
    ap.add_argument("--out-dir", required=True, help="Output directory")
    args = ap.parse_args()

    qt_dir = Path(args.qt_dir).resolve()
    mingw_dir = Path(args.mingw_dir).resolve()
    zlib_dir = Path(args.zlib_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    bundle_dir = out_dir / "bundle"
    for sub in ("platforms", "imageformats", "iconengines", "styles", "widgets"):
        (bundle_dir / sub).mkdir(parents=True, exist_ok=True)

    # 1. Build reproducible isolated breeze.dll (reusing M70 builder)
    breeze_out = out_dir / "breeze_build"
    run_cmd([
        sys.executable, "-B",
        str(REPO_ROOT / "tools" / "m70_qt_style" / "build_breeze_style.py"),
        "--tarball", str(Path(args.breeze_tarball).resolve()),
        "--qt-dir", str(qt_dir),
        "--mingw-dir", str(mingw_dir),
        "--out-dir", str(breeze_out),
    ])
    shutil.copy2(breeze_out / "styles" / "breeze.dll", bundle_dir / "styles" / "breeze.dll")
    breeze_src_tgz = breeze_out / "m70-breeze-5.27.11-corresponding-source.tar.gz"
    if not breeze_src_tgz.is_file():
        raise RuntimeError(f"Missing Breeze corresponding source tarball: {breeze_src_tgz}")
    shutil.copy2(breeze_src_tgz, out_dir / "m70-breeze-5.27.11-corresponding-source.tar.gz")

    # 1b. Build reproducible isolated kvantum.dll (WO-M75) when --kvantum-tarball is supplied
    if args.kvantum_tarball:
        kvantum_out = out_dir / "kvantum_build"
        run_cmd([
            sys.executable, "-B",
            str(REPO_ROOT / "tools" / "m75_kvantum" / "build_kvantum_style.py"),
            "--tarball", str(Path(args.kvantum_tarball).resolve()),
            "--qt-dir", str(qt_dir),
            "--mingw-dir", str(mingw_dir),
            "--out-dir", str(kvantum_out),
        ])
        shutil.copy2(kvantum_out / "styles" / "kvantum.dll", bundle_dir / "styles" / "kvantum.dll")
        kv_src_tgz = kvantum_out / "m75-kvantum-corresponding-source.tar.gz"
        if not kv_src_tgz.is_file():
            raise RuntimeError(f"Missing Kvantum corresponding source tarball: {kv_src_tgz}")
        shutil.copy2(kv_src_tgz, out_dir / "m75-kvantum-corresponding-source.tar.gz")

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

    obj_dir = out_dir / "m72_obj"
    obj_dir.mkdir(parents=True, exist_ok=True)

    # 2. Compile pinned static zlib inflate objects (0 extra runtime DLLs)
    zlib_objs: list[str] = []
    for zc in ZLIB_INFLATE_SRCS:
        zo = obj_dir / f"zlib_{zc}.o"
        run_cmd([str(gcc), "-O2", f"-I{zlib_dir}", "-c", str(zlib_dir / zc), "-o", str(zo)], env=env)
        zlib_objs.append(str(zo))

    # 3. Compile clean MIT C11 libraries
    panels_o  = obj_dir / "panels_config.o"
    colors_o  = obj_dir / "colors_parser.o"
    apps_o    = obj_dir / "apps_registry.o"
    arc_o     = obj_dir / "archive_importer.o"
    xz_o      = obj_dir / "xz_decode.o"
    deco_o    = obj_dir / "deco_baker.o"
    dllmain_o = obj_dir / "widget_dllmain.o"

    inc_pub = f"-I{REPO_ROOT / 'public' / 'include'}"
    for src, dst, extra in (
        (REPO_ROOT / "lib" / "paragon_shell" / "panels_config.c", panels_o, []),
        (REPO_ROOT / "lib" / "paragon_theme" / "colors_parser.c", colors_o, []),
        (REPO_ROOT / "lib" / "paragon_shell" / "apps_registry.c", apps_o, []),
        (REPO_ROOT / "lib" / "paragon_theme" / "xz_decode.c", xz_o, []),
        (REPO_ROOT / "lib" / "paragon_theme" / "archive_importer.c", arc_o, [f"-I{zlib_dir}"]),
        (REPO_ROOT / "lib" / "paragon_theme" / "deco_baker.c", deco_o, []),
    ):
        run_cmd([str(gcc), "-std=c11", "-O2", inc_pub, *extra, "-c", str(src), "-o", str(dst)], env=env)

    run_cmd([
        str(gxx), "-std=c++17", "-O2",
        "-c", str(REPO_ROOT / "apps" / "paragonshell" / "widgets" / "widget_dllmain.cpp"),
        "-o", str(dllmain_o),
    ], env=env)

    qt_inc_flags = [
        inc_pub,
        f"-I{qt_inc}",
        f"-I{qt_inc / 'QtCore'}",
        f"-I{qt_inc / 'QtGui'}",
        f"-I{qt_inc / 'QtWidgets'}",
    ]
    qt_defines = ["-DQT_NO_DEBUG", "-DQT_WIDGETS_LIB", "-DQT_GUI_LIB", "-DQT_CORE_LIB"]

    # 4. Compile PARAGONSET.EXE (+ 8.3 alias PRGNSET.EXE) — NO -lkernel32
    set_exe = bundle_dir / "PARAGONSET.EXE"
    run_cmd([
        str(gxx), "-std=c++17", "-O2", *qt_defines,
        "-Wl,--no-insert-timestamp", *qt_inc_flags,
        str(REPO_ROOT / "apps" / "paragonset" / "paragonset_main.cpp"),
        str(arc_o), str(xz_o), str(colors_o), str(panels_o), str(deco_o), *zlib_objs,
        f"-L{qt_lib}", "-lQt5Widgets", "-lQt5Gui", "-lQt5Core", "-luser32",
        "-o", str(set_exe),
    ], env=env)
    shutil.copy2(set_exe, bundle_dir / "PRGNSET.EXE")
    print(f"[M72_BUILD] BUILT PARAGONSET.EXE ({set_exe.stat().st_size} bytes)")

    # 5. Compile PRGNMON.EXE — NO -lkernel32
    mon_exe = bundle_dir / "PRGNMON.EXE"
    run_cmd([
        str(gxx), "-std=c++17", "-O2", *qt_defines,
        "-Wl,--no-insert-timestamp", *qt_inc_flags,
        str(REPO_ROOT / "apps" / "prgnmon" / "prgnmon_main.cpp"),
        f"-L{qt_lib}", "-lQt5Widgets", "-lQt5Gui", "-lQt5Core", "-luser32",
        "-o", str(mon_exe),
    ], env=env)
    print(f"[M72_BUILD] BUILT PRGNMON.EXE ({mon_exe.stat().st_size} bytes)")

    # 6. Compile upgraded PARAGONSHELL.EXE (+ PRGNSHL.EXE) & 10 widgets
    shell_exe = bundle_dir / "PARAGONSHELL.EXE"
    run_cmd([
        str(gxx), "-std=c++17", "-O2", *qt_defines,
        "-Wl,--no-insert-timestamp", *qt_inc_flags,
        str(REPO_ROOT / "apps" / "paragonshell" / "paragonshell_main.cpp"),
        str(panels_o), str(colors_o),
        f"-L{qt_lib}", "-lQt5Widgets", "-lQt5Gui", "-lQt5Core", "-luser32",
        "-o", str(shell_exe),
    ], env=env)
    shutil.copy2(shell_exe, bundle_dir / "PRGNSHL.EXE")

    widget_src_dir = REPO_ROOT / "apps" / "paragonshell" / "widgets"
    for stem, widget_id in WIDGET_PLUGINS:
        src = widget_src_dir / f"{stem}.cpp"
        moc_out = obj_dir / f"{stem}.moc"
        dll_out = bundle_dir / "widgets" / f"{stem}.dll"
        run_cmd([str(moc), *qt_defines, "-DQT_PLUGIN", *qt_inc_flags, str(src), "-o", str(moc_out)], env=env)
        run_cmd([
            str(gxx), "-std=c++17", "-O2", "-shared", *qt_defines, "-DQT_PLUGIN",
            "-Wl,--no-insert-timestamp", f"-I{obj_dir}", *qt_inc_flags,
            str(src), str(dllmain_o),
            *([str(apps_o)] if stem in ("w_launch", "w_quick") else []),
            f"-L{qt_lib}", "-lQt5Widgets", "-lQt5Gui", "-lQt5Core", "-luser32", "-lgdi32",
            "-o", str(dll_out),
        ], env=env)

    # 7. Stage Qt5 + MinGW runtime DLLs, plugins, configs, wallpapers, and test archive fixture
    for dll in ("Qt5Core.dll", "Qt5Gui.dll", "Qt5Widgets.dll", "Qt5Svg.dll"):
        shutil.copy2(qt_bin / dll, bundle_dir / dll)
    for dll in ("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll"):
        shutil.copy2(mingw_bin / dll, bundle_dir / dll)
    shutil.copy2(qt_plugins / "platforms" / "qwindows.dll", bundle_dir / "platforms" / "qwindows.dll")
    shutil.copy2(qt_plugins / "imageformats" / "qsvg.dll", bundle_dir / "imageformats" / "qsvg.dll")
    shutil.copy2(qt_plugins / "iconengines" / "qsvgicon.dll", bundle_dir / "iconengines" / "qsvgicon.dll")

    for cf in ("BreezeLight.colors", "BreezeDark.colors", "KvArc.colors", "KvArcDark.colors"):
        shutil.copy2(REPO_ROOT / "assets" / "themes" / "colors" / cf, bundle_dir / cf)
    shutil.copy2(REPO_ROOT / "assets" / "config" / "panels.default.json", bundle_dir / "panels.default.json")
    shutil.copy2(REPO_ROOT / "assets" / "config" / "apps.json", bundle_dir / "apps.json")
    for wp in ("paragon-breeze-light.svg", "paragon-breeze-dark.svg", "classic-nt.svg"):
        shutil.copy2(REPO_ROOT / "assets" / "wallpapers" / wp, bundle_dir / wp)
    kv_assets = REPO_ROOT / "assets" / "themes" / "kvantum"
    if kv_assets.is_dir():
        kv_dst = bundle_dir / "Kvantum"
        if kv_dst.exists():
            shutil.rmtree(kv_dst)
        shutil.copytree(kv_assets, kv_dst)

    # Generate positive THEMEPK.ZIP fixture for live QEMU import verification
    fix_dir = out_dir / "m72_fix_tmp"
    run_cmd([sys.executable, "-B", str(REPO_ROOT / "tools" / "m72_apps" / "gen_m72_test_fixtures.py"), str(fix_dir)])
    shutil.copy2(fix_dir / "pos_theme.zip", bundle_dir / "THEMEPK.ZIP")

    # 8. Write bundle manifest
    files = {}
    for p in sorted(bundle_dir.rglob("*")):
        if p.is_file():
            rel = p.relative_to(bundle_dir).as_posix()
            files[rel] = {"bytes": p.stat().st_size, "sha256": sha256_file(p)}

    manifest = {
        "schema": "paragon-m72-win-bundle-v1",
        "binaries": ["PARAGONSET.EXE", "PRGNMON.EXE", "PARAGONSHELL.EXE"],
        "widgets": [f"widgets/{s}.dll" for s, _ in WIDGET_PLUGINS],
        "files": files,
    }
    (out_dir / "m72_win_bundle_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"[M72_BUILD] PASS staged {len(files)} files in {bundle_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
