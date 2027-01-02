#!/usr/bin/env python3
"""
Paragon OS WO-M75 — Reproducible Offline MinGW-w64 Builder for Isolated Kvantum QStylePlugin.

Compiles upstream tsujan/Kvantum 1.1.9 (Qt 5.15.2 style sources under Kvantum/style/qt5/)
against ICU-free Qt 5.15.2 win64_mingw81 while stripping qt5-x11extras, libX11, libXext,
and KWindowSystem blur paths via third_party/kvantum/shim/, and keeping DllMain pure-return
to prevent QPluginLoader loader-lock deadlocks.

Applies minimal Win32/Paragon INI fixups (QSettings::NativeFormat -> QSettings::IniFormat
and fallback lookup to DATADIR/Kvantum/kvantum.kvconfig + appDir/Kvantum/kvantum.kvconfig)
and packages the exact modified sources + shim + build script into the deterministic
corresponding-source tarball (m75-kvantum-corresponding-source.tar.gz) for GPL-3.0-or-later
compliance alongside clean MIT Paragon OS binaries.

Verifies Build 1 == Build 2 SHA-256 reproducibility for styles/kvantum.dll.
"""

from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile

KVANTUM_VERSION = "1.1.9"
KVANTUM_TAG = "V1.1.9"
KVANTUM_COMMIT = "7ffda1bab2a08f566eaa8d371a2381357e5b1f8b"
KVANTUM_TARBALL_SHA256 = "1104eec6403d5d7b57b60ab0af3736928ca81e435e9ccc9ad8e94a00c62feecc"

QT5_STYLE_SRCS = [
    "qt5/Kvantum5.cpp",
    "qt5/KvantumPlugin5.cpp",
    "qt5/ThemeConfig5.cpp",
    "qt5/animation5.cpp",
    "qt5/blurhelper5.cpp",
    "qt5/eventFiltering5.cpp",
    "qt5/polishing5.cpp",
    "qt5/rendering5.cpp",
    "qt5/shortcuthandler5.cpp",
    "qt5/standardIcons5.cpp",
    "qt5/viewItems5.cpp",
    "qt5/windowmanager5.cpp",
]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def run_cmd(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> str:
    res = subprocess.run(
        cmd,
        cwd=str(cwd) if cwd else None,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    if res.returncode != 0:
        raise RuntimeError(f"Command failed ({res.returncode}): {' '.join(cmd)}\n{res.stdout}")
    return res.stdout


def extract_kvantum_subset(tarball: Path, dest_dir: Path) -> None:
    root_prefix = f"Kvantum-{KVANTUM_VERSION}/"
    prefixes = (
        f"{root_prefix}Kvantum/style/qt5/",
        f"{root_prefix}Kvantum/style/themeconfig/default",
        f"{root_prefix}Kvantum/COPYING",
    )
    with tarfile.open(tarball, "r:gz") as tf:
        for m in tf.getmembers():
            if not m.isfile():
                continue
            if not any(m.name.startswith(p) for p in prefixes):
                continue
            rel = m.name[len(root_prefix):]
            out = dest_dir / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            fobj = tf.extractfile(m)
            if fobj is not None:
                out.write_bytes(fobj.read())


def apply_paragon_win32_patches(style_dir: Path) -> None:
    """
    Minimal deterministic Win32/Paragon OS adaptations:
      1. QSettings::NativeFormat -> QSettings::IniFormat so .kvconfig files are read
         from disk rather than Win32 Registry keys on _WIN32.
      2. Add DATADIR/Kvantum/kvantum.kvconfig and applicationDirPath()/Kvantum/kvantum.kvconfig
         fallback lookup for themeChooserFile, plus applicationDirPath()/Kvantum/<theme>
         fallback so both installed Paragon OS and standalone test harnesses locate themes.
    """
    kv5 = style_dir / "qt5" / "Kvantum5.cpp"
    txt = kv5.read_text(encoding="utf-8")
    if "QSettings::NativeFormat" not in txt:
        raise RuntimeError("Expected QSettings::NativeFormat in Kvantum5.cpp")
    txt = txt.replace("QSettings::NativeFormat", "QSettings::IniFormat")

    anchor = "  if (!themeChooserFile.isEmpty())"
    fallback_snippet = (
        "  if (themeChooserFile.isEmpty()) {\n"
        "    QString appCfg = QCoreApplication::applicationDirPath() + QStringLiteral(\"/Kvantum/kvantum.kvconfig\");\n"
        "    QString sysCfg = QString(DATADIR) + QStringLiteral(\"/Kvantum/kvantum.kvconfig\");\n"
        "    if (QFile::exists(appCfg)) themeChooserFile = appCfg;\n"
        "    else if (QFile::exists(sysCfg)) themeChooserFile = sysCfg;\n"
        "  }\n"
    )
    if anchor not in txt:
        raise RuntimeError("Expected themeChooserFile anchor in Kvantum5.cpp")
    txt = txt.replace(anchor, fallback_snippet + anchor, 1)
    kv5.write_text(txt, encoding="utf-8")

    tc5 = style_dir / "qt5" / "ThemeConfig5.cpp"
    tc_txt = tc5.read_text(encoding="utf-8")
    if "QSettings::NativeFormat" not in tc_txt:
        raise RuntimeError("Expected QSettings::NativeFormat in ThemeConfig5.cpp")
    tc_txt = tc_txt.replace("QSettings::NativeFormat", "QSettings::IniFormat")
    tc5.write_text(tc_txt, encoding="utf-8")


def build_corresponding_source_tarball(
    extracted_dir: Path,
    shim_dir: Path,
    script_path: Path,
    out_tgz: Path,
    epoch: int,
) -> str:
    entries: list[tuple[str, bytes]] = []
    top = f"kvantum-{KVANTUM_VERSION}-paragon-qt5"
    for base, prefix in (
        (extracted_dir, top),
        (shim_dir, f"{top}/paragon-shim"),
    ):
        for p in sorted(base.rglob("*")):
            if p.is_file():
                rel = p.relative_to(base).as_posix()
                entries.append((f"{prefix}/{rel}", p.read_bytes()))
    entries.append((f"{top}/build_kvantum_style.py", script_path.read_bytes()))
    entries.sort(key=lambda x: x[0])

    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, mtime=epoch, compresslevel=6) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tf:
            for arcname, data in entries:
                ti = tarfile.TarInfo(name=arcname)
                ti.size = len(data)
                ti.mtime = epoch
                ti.mode = 0o644
                ti.uid = 0
                ti.gid = 0
                ti.uname = "root"
                ti.gname = "root"
                tf.addfile(ti, io.BytesIO(data))
    out_tgz.parent.mkdir(parents=True, exist_ok=True)
    out_tgz.write_bytes(buf.getvalue())
    return sha256_file(out_tgz)


def find_qobject_headers(qt5_dir: Path) -> list[Path]:
    headers: list[Path] = []
    for p in sorted(qt5_dir.rglob("*.h")):
        txt = p.read_text(encoding="utf-8", errors="ignore")
        if "Q_OBJECT" in txt or "Q_GADGET" in txt:
            headers.append(p)
    return headers


def compile_once(
    tarball: Path,
    shim_dir: Path,
    qt_dir: Path,
    mingw_dir: Path,
    work_dir: Path,
    out_dll: Path,
    jobs: int,
) -> None:
    src_dir = work_dir / "src"
    obj_dir = work_dir / "obj"
    moc_dir = work_dir / "moc"
    obj_dir.mkdir(parents=True, exist_ok=True)
    moc_dir.mkdir(parents=True, exist_ok=True)

    extract_kvantum_subset(tarball, src_dir)
    style_dir = src_dir / "Kvantum" / "style"
    qt5_dir = style_dir / "qt5"
    apply_paragon_win32_patches(style_dir)

    exe_ext = ".exe" if os.name == "nt" else ""
    qt_bin = qt_dir / "bin"
    mingw_bin = mingw_dir / "bin"
    moc = qt_bin / f"moc{exe_ext}"
    rcc = qt_bin / f"rcc{exe_ext}"
    gxx = mingw_bin / f"g++{exe_ext}"
    if not gxx.is_file():
        gxx = mingw_bin / "x86_64-w64-mingw32-g++"
    for tool_name, tool_path in (("moc", moc), ("rcc", rcc), ("g++", gxx)):
        if not tool_path.is_file():
            raise FileNotFoundError(f"Missing required tool {tool_name}: {tool_path}")

    qt_inc = qt_dir / "include"
    qt_lib = qt_dir / "lib"

    env = os.environ.copy()
    env["PATH"] = f"{mingw_bin}{os.pathsep}{qt_bin}{os.pathsep}{env.get('PATH', '')}"
    env["TZ"] = "UTC"

    inc_flags = [
        f"-I{shim_dir}",
        f"-I{style_dir}",
        f"-I{qt5_dir}",
        f"-I{qt_inc}",
        f"-I{qt_inc / 'QtCore'}",
        f"-I{qt_inc / 'QtGui'}",
        f"-I{qt_inc / 'QtWidgets'}",
        f"-I{qt_inc / 'QtSvg'}",
    ]
    defs = [
        "-D_USE_MATH_DEFINES",
        "-DQT_NO_DEBUG",
        "-DQT_PLUGIN",
        "-DQT_WIDGETS_LIB",
        "-DQT_GUI_LIB",
        "-DQT_SVG_LIB",
        "-DQT_CORE_LIB",
        '-DDATADIR="C:/APEX/PARAGON/THEMES"',
    ]

    # 1. Generate Qt resource for built-in default Kvantum theme
    qrc_src = style_dir / "themeconfig" / "defaulttheme.qrc"
    qrc_cpp = moc_dir / "qrc_defaulttheme.cpp"
    run_cmd([str(rcc), "--name", "defaulttheme", str(qrc_src), "-o", str(qrc_cpp)],
            cwd=style_dir, env=env)

    # 2. Run moc on all qt5 Q_OBJECT headers
    moc_srcs: list[Path] = []
    for h in find_qobject_headers(qt5_dir):
        rel_id = h.relative_to(qt5_dir).as_posix().replace("/", "_").replace(".", "_")
        moc_cpp = moc_dir / f"moc_{rel_id}.cpp"
        cmd = [str(moc)] + defs + inc_flags + [str(h), "-o", str(moc_cpp)]
        run_cmd(cmd, cwd=qt5_dir, env=env)
        moc_srcs.append(moc_cpp)

    # 3. Collect all translation units in deterministic sorted order
    tus: list[tuple[Path, str]] = []
    for rel in sorted(QT5_STYLE_SRCS):
        tus.append((style_dir / rel, f"kv_{rel.replace('/', '_')}"))
    tus.append((qrc_cpp, "qrc_defaulttheme.cpp"))
    tus.append((shim_dir / "kvantum_dllmain.cpp", "shim_kvantum_dllmain.cpp"))
    for mcpp in sorted(moc_srcs):
        tus.append((mcpp, f"moc_{mcpp.name}"))

    prefix_maps = [
        f"-ffile-prefix-map={work_dir}=/kvantum-build",
        f"-ffile-prefix-map={shim_dir}=/kvantum-shim",
        f"-ffile-prefix-map={qt_dir}=/qt5",
        f"-ffile-prefix-map={mingw_dir}=/mingw64",
    ]

    def compile_tu(item: tuple[Path, str]) -> Path:
        src, tag = item
        obj = obj_dir / f"{tag}.o"
        cmd = [
            str(gxx),
            "-std=c++17",
            "-O2",
            "-fno-ident",
            f"-frandom-seed=paragon-m75-{tag}",
            "-Wno-deprecated-declarations",
            "-Wno-unused-parameter",
            "-Wno-switch",
        ] + prefix_maps + defs + inc_flags + ["-c", str(src), "-o", str(obj)]
        run_cmd(cmd, cwd=qt5_dir, env=env)
        return obj

    objs: list[Path] = []
    with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        for obj in pool.map(compile_tu, tus):
            objs.append(obj)

    # 4. Link isolated QStylePlugin DLL (deterministic timestamp, zero X11/KF5)
    out_dll.parent.mkdir(parents=True, exist_ok=True)
    link_cmd = [
        str(gxx),
        "-shared",
        "-Wl,--no-insert-timestamp",
        "-Wl,--image-base,0x69400000",
        "-Wl,--strip-all",
        "-o", str(out_dll),
    ] + [str(o) for o in objs] + [
        f"-L{qt_lib}",
        "-lQt5Widgets",
        "-lQt5Gui",
        "-lQt5Svg",
        "-lQt5Core",
    ]
    run_cmd(link_cmd, cwd=work_dir, env=env)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build reproducible isolated kvantum.dll QStylePlugin")
    ap.add_argument("--tarball", required=True, help="Path to Kvantum-1.1.9.tar.gz")
    ap.add_argument("--qt-dir", required=True, help="Path to Qt 5.15.2 mingw81_64 root")
    ap.add_argument("--mingw-dir", required=True, help="Path to MinGW 8.1.0 x64 root")
    ap.add_argument("--out-dir", required=True, help="Output directory")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4, help="Parallel compile jobs")
    ap.add_argument("--skip-repro", action="store_true", help="Skip Build 1 == Build 2 double-build")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    shim_dir = repo_root / "third_party" / "kvantum" / "shim"
    tarball = Path(args.tarball).resolve()
    qt_dir = Path(args.qt_dir).resolve()
    mingw_dir = Path(args.mingw_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    actual_sha = sha256_file(tarball)
    if actual_sha != KVANTUM_TARBALL_SHA256:
        raise ValueError(
            f"SHA-256 mismatch for {tarball}: got {actual_sha}, expected {KVANTUM_TARBALL_SHA256}"
        )

    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "1735257600"))
    out_dll = out_dir / "styles" / "kvantum.dll"

    work_dir = out_dir / "_work"
    shutil.rmtree(work_dir, ignore_errors=True)
    work_dir.mkdir(parents=True, exist_ok=True)
    try:
        compile_once(tarball, shim_dir, qt_dir, mingw_dir, work_dir, out_dll, args.jobs)
        sha1 = sha256_file(out_dll)

        src_tgz = out_dir / "m75-kvantum-corresponding-source.tar.gz"
        src_sha = build_corresponding_source_tarball(
            work_dir / "src", shim_dir, Path(__file__).resolve(), src_tgz, epoch
        )
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)

    repro_verified = False
    if not args.skip_repro:
        work_dir.mkdir(parents=True, exist_ok=True)
        dll2 = out_dir / "_b2" / "kvantum.dll"
        try:
            compile_once(tarball, shim_dir, qt_dir, mingw_dir, work_dir, dll2, args.jobs)
            sha2 = sha256_file(dll2)
            if sha1 != sha2:
                b1 = out_dll.read_bytes()
                b2 = dll2.read_bytes()
                diffs = [i for i in range(min(len(b1), len(b2))) if b1[i] != b2[i]][:16]
                raise RuntimeError(
                    f"Build 1 != Build 2 SHA-256 for kvantum.dll: {sha1} != {sha2} "
                    f"(len1={len(b1)} len2={len(b2)} first_diff_offsets={diffs})"
                )
            repro_verified = True
        finally:
            shutil.rmtree(work_dir, ignore_errors=True)
            shutil.rmtree(out_dir / "_b2", ignore_errors=True)

    manifest = {
        "component": "tsujan/Kvantum Qt5 QStylePlugin",
        "version": KVANTUM_VERSION,
        "upstream_tag": KVANTUM_TAG,
        "upstream_commit": KVANTUM_COMMIT,
        "upstream_tarball_sha256": KVANTUM_TARBALL_SHA256,
        "license_spdx": "GPL-3.0-or-later",
        "isolation": "runtime QStylePlugin DLL (\\APEX\\QT5\\styles\\kvantum.dll); zero GPL code linked into MIT Paragon binaries",
        "kvantum_dll": str(out_dll),
        "kvantum_dll_bytes": out_dll.stat().st_size,
        "kvantum_dll_sha256": sha1,
        "repro_build1_eq_build2": repro_verified,
        "corresponding_source_tar_gz": str(src_tgz),
        "corresponding_source_bytes": src_tgz.stat().st_size,
        "corresponding_source_sha256": src_sha,
    }
    (out_dir / "m75_kvantum_build_manifest.json").write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )
    print(
        f"[M75_KVANTUM] PASS kvantum.dll={out_dll.stat().st_size} B "
        f"repro={repro_verified} sha256={sha1[:16]}... "
        f"src_tgz={src_tgz.stat().st_size} B"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
