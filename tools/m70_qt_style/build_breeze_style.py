#!/usr/bin/env python3
"""
Paragon OS M70 — Reproducible Offline MinGW-w64 Builder for Isolated Breeze QStylePlugin.

Compiles strictly upstream plasma/breeze 5.27.11 kstyle + libbreezecommon
against ICU-free Qt 5.15.2 win64_mingw81 (disabling kdecoration, X11/xcb,
KWindowSystem, QtQuick/Kirigami, and D-Bus via third_party/breeze/shim/) into
an isolated runtime QStylePlugin DLL (styles/breeze.dll).

Verifies Build 1 == Build 2 SHA-256 reproducibility and emits the deterministic
corresponding-source tarball (m70-breeze-5.27.11-corresponding-source.tar.gz)
for GPL-2.0/3.0 compliance alongside clean MIT Paragon OS binaries.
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
import sys
import tarfile
import tempfile

BREEZE_VERSION = "5.27.11"
BREEZE_COMMIT = "e0174c02cee9aa6f1b73aac18bb8a6331e17c1f2"
BREEZE_TARBALL_SHA256 = "14756a2fe5bc3db11ca954ff0df9b98e8d78ada4b231111780c42ee627dd4cab"

KSTYLE_SRCS = [
    "animations/breezeanimation.cpp",
    "animations/breezeanimations.cpp",
    "animations/breezeanimationdata.cpp",
    "animations/breezebaseengine.cpp",
    "animations/breezebusyindicatordata.cpp",
    "animations/breezebusyindicatorengine.cpp",
    "animations/breezedialdata.cpp",
    "animations/breezedialengine.cpp",
    "animations/breezeenabledata.cpp",
    "animations/breezegenericdata.cpp",
    "animations/breezeheaderviewdata.cpp",
    "animations/breezeheaderviewengine.cpp",
    "animations/breezescrollbardata.cpp",
    "animations/breezescrollbarengine.cpp",
    "animations/breezespinboxengine.cpp",
    "animations/breezespinboxdata.cpp",
    "animations/breezestackedwidgetdata.cpp",
    "animations/breezestackedwidgetengine.cpp",
    "animations/breezetabbarengine.cpp",
    "animations/breezetabbardata.cpp",
    "animations/breezetoolboxengine.cpp",
    "animations/breezetransitiondata.cpp",
    "animations/breezetransitionwidget.cpp",
    "animations/breezewidgetstateengine.cpp",
    "animations/breezewidgetstatedata.cpp",
    "debug/breezewidgetexplorer.cpp",
    "breezeaddeventfilter.cpp",
    "breezeblurhelper.cpp",
    "breezeframeshadow.cpp",
    "breezehelper.cpp",
    "breezemdiwindowshadow.cpp",
    "breezemnemonics.cpp",
    "breezepropertynames.cpp",
    "breezeshadowhelper.cpp",
    "breezesplitterproxy.cpp",
    "breezestyle.cpp",
    "breezestyleplugin.cpp",
    "breezetileset.cpp",
    "breezewindowmanager.cpp",
    "breezetoolsareamanager.cpp",
]

SHIM_MOC_HEADERS = [
    "KConfigWatcher",
    "KIconLoader",
    "KWindowSystem",
    "KWindowShadow",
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


def extract_breeze_subset(tarball: Path, dest_dir: Path) -> None:
    prefixes = (
        f"breeze-{BREEZE_VERSION}/kstyle/",
        f"breeze-{BREEZE_VERSION}/libbreezecommon/",
        f"breeze-{BREEZE_VERSION}/LICENSES/",
    )
    with tarfile.open(tarball, "r:xz") as tf:
        for m in tf.getmembers():
            if not m.isfile():
                continue
            if not any(m.name.startswith(p) for p in prefixes):
                continue
            if "/kstyle/config/" in m.name:
                continue
            rel = m.name.split("/", 1)[1]
            out = dest_dir / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            fobj = tf.extractfile(m)
            if fobj is not None:
                out.write_bytes(fobj.read())


def build_corresponding_source_tarball(
    extracted_dir: Path,
    shim_dir: Path,
    script_path: Path,
    out_tgz: Path,
    epoch: int,
) -> str:
    entries: list[tuple[str, bytes]] = []
    for base, prefix in (
        (extracted_dir, f"breeze-{BREEZE_VERSION}-paragon-kstyle"),
        (shim_dir, f"breeze-{BREEZE_VERSION}-paragon-kstyle/paragon-shim"),
    ):
        for p in sorted(base.rglob("*")):
            if p.is_file():
                rel = p.relative_to(base).as_posix()
                entries.append((f"{prefix}/{rel}", p.read_bytes()))
    entries.append(
        (f"breeze-{BREEZE_VERSION}-paragon-kstyle/build_breeze_style.py", script_path.read_bytes())
    )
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


def find_qobject_headers(kstyle_dir: Path) -> list[Path]:
    headers: list[Path] = []
    for p in sorted(kstyle_dir.rglob("*.h")):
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

    extract_breeze_subset(tarball, src_dir)
    kstyle_dir = src_dir / "kstyle"
    common_dir = src_dir / "libbreezecommon"

    exe_ext = ".exe" if os.name == "nt" else ""
    qt_bin = qt_dir / "bin"
    mingw_bin = mingw_dir / "bin"
    moc = qt_bin / f"moc{exe_ext}"
    gxx = mingw_bin / f"g++{exe_ext}"
    if not gxx.is_file():
        gxx = mingw_bin / "x86_64-w64-mingw32-g++"
    if not moc.is_file():
        raise FileNotFoundError(f"Missing Qt moc: {moc}")
    if not gxx.is_file():
        raise FileNotFoundError(f"Missing MinGW g++: {gxx}")

    qt_inc = qt_dir / "include"
    qt_lib = qt_dir / "lib"

    env = os.environ.copy()
    env["PATH"] = f"{mingw_bin}{os.pathsep}{qt_bin}{os.pathsep}{env.get('PATH', '')}"
    env["TZ"] = "UTC"

    inc_flags = [
        f"-I{shim_dir}",
        f"-I{kstyle_dir}",
        f"-I{kstyle_dir / 'animations'}",
        f"-I{kstyle_dir / 'debug'}",
        f"-I{common_dir}",
        f"-I{qt_inc}",
        f"-I{qt_inc / 'QtCore'}",
        f"-I{qt_inc / 'QtGui'}",
        f"-I{qt_inc / 'QtWidgets'}",
    ]
    defs = [
        "-D_USE_MATH_DEFINES",
        "-DQT_NO_DEBUG",
        "-DQT_PLUGIN",
        "-DQT_WIDGETS_LIB",
        "-DQT_GUI_LIB",
        "-DQT_CORE_LIB",
    ]

    # 1. Run moc on all kstyle Q_OBJECT headers and shim Q_OBJECT headers
    moc_srcs: list[Path] = []
    qobj_headers = find_qobject_headers(kstyle_dir)
    for h in qobj_headers:
        rel_id = h.relative_to(kstyle_dir).as_posix().replace("/", "_").replace(".", "_")
        moc_cpp = moc_dir / f"moc_{rel_id}.cpp"
        extra_moc = ["-b", "breezeshadowhelper.h"] if h.name == "breezemdiwindowshadow.h" else []
        cmd = [str(moc)] + extra_moc + defs + inc_flags + [str(h), "-o", str(moc_cpp)]
        run_cmd(cmd, cwd=kstyle_dir, env=env)
        moc_srcs.append(moc_cpp)

    for sh in SHIM_MOC_HEADERS:
        h = shim_dir / sh
        moc_cpp = moc_dir / f"moc_shim_{sh}.cpp"
        cmd = [str(moc)] + defs + inc_flags + [str(h), "-o", str(moc_cpp)]
        run_cmd(cmd, cwd=kstyle_dir, env=env)
        moc_srcs.append(moc_cpp)

    # 2. Collect all translation units in deterministic sorted order
    tus: list[tuple[Path, str]] = []
    for rel in sorted(KSTYLE_SRCS):
        tus.append((kstyle_dir / rel, f"kstyle_{rel.replace('/', '_')}"))
    tus.append((common_dir / "breezeboxshadowrenderer.cpp", "common_breezeboxshadowrenderer.cpp"))
    tus.append((shim_dir / "breeze_dllmain.cpp", "shim_breeze_dllmain.cpp"))
    for mcpp in sorted(moc_srcs):
        tus.append((mcpp, f"moc_{mcpp.name}"))

    prefix_maps = [
        f"-ffile-prefix-map={work_dir}=/breeze-build",
        f"-ffile-prefix-map={shim_dir}=/breeze-shim",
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
            f"-frandom-seed=paragon-m70-{tag}",
            "-Wno-deprecated-declarations",
            "-Wno-unused-parameter",
            "-Wno-switch",
        ] + prefix_maps + defs + inc_flags + ["-c", str(src), "-o", str(obj)]
        run_cmd(cmd, cwd=kstyle_dir, env=env)
        return obj

    objs: list[Path] = []
    with ThreadPoolExecutor(max_workers=max(1, jobs)) as pool:
        for obj in pool.map(compile_tu, tus):
            objs.append(obj)

    # 3. Link isolated QStylePlugin DLL (deterministic timestamp, zero DBus/KF5)
    out_dll.parent.mkdir(parents=True, exist_ok=True)
    link_cmd = [
        str(gxx),
        "-shared",
        "-Wl,--no-insert-timestamp",
        "-Wl,--image-base,0x69000000",
        "-Wl,--strip-all",
        "-o", str(out_dll),
    ] + [str(o) for o in objs] + [
        f"-L{qt_lib}",
        "-lQt5Widgets",
        "-lQt5Gui",
        "-lQt5Core",
    ]
    run_cmd(link_cmd, cwd=work_dir, env=env)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build reproducible isolated breeze.dll QStylePlugin")
    ap.add_argument("--tarball", required=True, help="Path to breeze-5.27.11.tar.xz")
    ap.add_argument("--qt-dir", required=True, help="Path to Qt 5.15.2 mingw81_64 root")
    ap.add_argument("--mingw-dir", required=True, help="Path to MinGW 8.1.0 x64 root")
    ap.add_argument("--out-dir", required=True, help="Output directory")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4, help="Parallel compile jobs")
    ap.add_argument("--skip-repro", action="store_true", help="Skip Build 1 == Build 2 double-build")
    args = ap.parse_args()

    repo_root = Path(__file__).resolve().parents[2]
    shim_dir = repo_root / "third_party" / "breeze" / "shim"
    tarball = Path(args.tarball).resolve()
    qt_dir = Path(args.qt_dir).resolve()
    mingw_dir = Path(args.mingw_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    actual_sha = sha256_file(tarball)
    if actual_sha != BREEZE_TARBALL_SHA256:
        raise ValueError(
            f"SHA-256 mismatch for {tarball}: got {actual_sha}, expected {BREEZE_TARBALL_SHA256}"
        )

    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "1735257600"))
    out_dll = out_dir / "styles" / "breeze.dll"

    work_dir = out_dir / "_work"
    shutil.rmtree(work_dir, ignore_errors=True)
    work_dir.mkdir(parents=True, exist_ok=True)
    try:
        compile_once(tarball, shim_dir, qt_dir, mingw_dir, work_dir, out_dll, args.jobs)
        sha1 = sha256_file(out_dll)

        src_tgz = out_dir / f"m70-breeze-{BREEZE_VERSION}-corresponding-source.tar.gz"
        src_sha = build_corresponding_source_tarball(
            work_dir / "src", shim_dir, Path(__file__).resolve(), src_tgz, epoch
        )
    finally:
        shutil.rmtree(work_dir, ignore_errors=True)

    repro_verified = False
    sha2 = None
    if not args.skip_repro:
        work_dir.mkdir(parents=True, exist_ok=True)
        dll2 = out_dir / "_b2" / "breeze.dll"
        try:
            compile_once(tarball, shim_dir, qt_dir, mingw_dir, work_dir, dll2, args.jobs)
            sha2 = sha256_file(dll2)
            if sha1 != sha2:
                b1 = out_dll.read_bytes()
                b2 = dll2.read_bytes()
                diffs = [i for i in range(min(len(b1), len(b2))) if b1[i] != b2[i]][:16]
                raise RuntimeError(
                    f"Build 1 != Build 2 SHA-256 for breeze.dll: {sha1} != {sha2} "
                    f"(len1={len(b1)} len2={len(b2)} first_diff_offsets={diffs})"
                )
            repro_verified = True
        finally:
            shutil.rmtree(work_dir, ignore_errors=True)
            shutil.rmtree(out_dir / "_b2", ignore_errors=True)

    manifest = {
        "component": "plasma/breeze kstyle QStylePlugin",
        "version": BREEZE_VERSION,
        "upstream_commit": BREEZE_COMMIT,
        "upstream_tarball_sha256": BREEZE_TARBALL_SHA256,
        "license_spdx": "GPL-2.0-or-later",
        "isolation": "runtime QStylePlugin DLL (\\APEX\\QT5\\styles\\breeze.dll); zero GPL code linked into MIT Paragon binaries",
        "breeze_dll": str(out_dll),
        "breeze_dll_bytes": out_dll.stat().st_size,
        "breeze_dll_sha256": sha1,
        "repro_build1_eq_build2": repro_verified,
        "corresponding_source_tar_gz": str(src_tgz),
        "corresponding_source_bytes": src_tgz.stat().st_size,
        "corresponding_source_sha256": src_sha,
    }
    (out_dir / "m70_breeze_build_manifest.json").write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )
    print(
        f"[M70_BREEZE] PASS breeze.dll={out_dll.stat().st_size} B "
        f"repro={repro_verified} sha256={sha1[:16]}... "
        f"src_tgz={src_tgz.stat().st_size} B"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
