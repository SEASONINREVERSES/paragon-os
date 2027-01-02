#!/usr/bin/env python3
"""Generate positive and malicious negative archive fixtures (.zip, .tar.gz, .tar.xz)
for M72 host ASan+UBSan and live QEMU qualification tests."""

from __future__ import annotations

import io
import os
from pathlib import Path
import struct
import sys
import tarfile
import zipfile


def make_valid_xcursor() -> bytes:
    # Minimal valid Xcursor header: magic "Xcur", header_size=16, version=0x10000, ntoc=1
    hdr = struct.pack("<IIII", 0x72756358, 16, 0x00010000, 1)
    toc = struct.pack("<III", 0xFFFD0002, 24, 28)
    # Minimal 1x1 image chunk
    img = struct.pack("<IIIIIIIII", 36, 0xFFFD0002, 24, 1, 1, 1, 0, 0, 0) + struct.pack("<I", 0xFFFFFFFF)
    return hdr + toc + img


def build_positive_files() -> dict[str, bytes]:
    return {
        "MyTheme/MyTheme.colors": b"[General]\nName=MyTheme\n[Colors:Window]\nBackgroundNormal=240,242,245\nForegroundNormal=35,38,41\n",
        "MyTheme/icons/index.theme": b"[Icon Theme]\nName=MyIcons\nDirectories=24x24/actions\n",
        "MyTheme/icons/24x24/actions/go-home.svg": b"<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24'><rect width='24' height='24' fill='currentColor'/></svg>",
        "MyTheme/cursors/left_ptr": make_valid_xcursor(),
        "MyTheme/deco/deco.ini": b"[paragon-deco]\nname=MyDeco\ntitlebar_height=28\nborder_width=2\n",
        "MyTheme/wallpapers/custom-sky.svg": b"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 640 360'><rect width='640' height='360' fill='#2980B9'/></svg>",
        "MyTheme/LICENSE": b"MIT License\n",
    }


def write_tar(path: Path, mode: str, files: dict[str, bytes], symlinks: list[tuple[str, str]]) -> None:
    with tarfile.open(path, mode) as tf:
        for name, data in files.items():
            ti = tarfile.TarInfo(name=name)
            ti.size = len(data)
            tf.addfile(ti, io.BytesIO(data))
        for link_name, target in symlinks:
            ti = tarfile.TarInfo(name=link_name)
            ti.type = tarfile.SYMTYPE
            ti.linkname = target
            tf.addfile(ti)


def write_zip(path: Path, files: dict[str, bytes], symlinks: list[tuple[str, str]]) -> None:
    with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for name, data in files.items():
            zf.writestr(name, data)
        for link_name, target in symlinks:
            zi = zipfile.ZipInfo(link_name)
            zi.create_system = 3  # Unix
            zi.external_attr = (0o120777 << 16)
            zf.writestr(zi, target.encode("utf-8"))


def generate_all(out_dir: Path) -> None:
    out_dir.mkdir(parents=True, exist_ok=True)
    pos_files = build_positive_files()
    pos_symlinks = [
        ("MyTheme/icons/24x24/actions/home-alias.svg", "go-home.svg"),
        ("MyTheme/cursors/arrow", "left_ptr"),
    ]

    # Positive fixtures across all 3 formats
    write_zip(out_dir / "pos_theme.zip", pos_files, pos_symlinks)
    write_tar(out_dir / "pos_theme.tar.gz", "w:gz", pos_files, pos_symlinks)
    write_tar(out_dir / "pos_theme.tar.xz", "w:xz", pos_files, pos_symlinks)

    # Malicious negative fixtures
    bad_exts = [
        ("neg_so.tar.gz", "evil/libbad.so", b"\x7fELF"),
        ("neg_exe.zip", "evil/payload.exe", b"MZ\x90\x00"),
        ("neg_qml.tar.xz", "evil/script.qml", b"import QtQuick 2.0\n"),
        ("neg_sh.tar.gz", "evil/run.sh", b"#!/bin/sh\nrm -rf /\n"),
        ("neg_unknown_bin.zip", "evil/mystery", b"\xde\xad\xbe\xef" * 8),
    ]
    for fname, entry, payload in bad_exts:
        fmap = dict(pos_files)
        fmap[entry] = payload
        if fname.endswith(".zip"):
            write_zip(out_dir / fname, fmap, [])
        elif fname.endswith(".tar.gz"):
            write_tar(out_dir / fname, "w:gz", fmap, [])
        else:
            write_tar(out_dir / fname, "w:xz", fmap, [])

    # Path traversal fixtures
    write_tar(out_dir / "neg_traversal.tar.gz", "w:gz",
              {"../escape.colors": b"[General]\nName=Bad\n"}, [])
    write_zip(out_dir / "neg_abs.zip",
              {"/etc/evil.colors": b"[General]\nName=Bad\n"}, [])
    write_zip(out_dir / "neg_drive.zip",
              {"C:/Windows/evil.ini": b"[bad]\n"}, [])

    # Escaping symlink & symlink loop
    write_tar(out_dir / "neg_symlink_escape.tar.gz", "w:gz",
              pos_files, [("MyTheme/escape.svg", "../../../etc/passwd")])
    write_tar(out_dir / "neg_symlink_loop.tar.gz", "w:gz",
              pos_files, [("MyTheme/a.svg", "b.svg"), ("MyTheme/b.svg", "a.svg")])

    # Decompression bomb (compresses tiny, expands to 2 MiB; tested with 256 KiB cap)
    write_tar(out_dir / "neg_bomb.tar.gz", "w:gz",
              {"MyTheme/huge.txt": b"A" * (2 * 1024 * 1024)}, [])
    write_tar(out_dir / "neg_bomb.tar.xz", "w:xz",
              {"MyTheme/huge.txt": b"B" * (2 * 1024 * 1024)}, [])

    # WO-M75: Positive Kvantum bundle (.kvconfig + .svg + paired .colors)
    kv_files = {
        "KvSample/KvSample.kvconfig": b"[%General]\nauthor=Paragon\n[GeneralColors]\nwindow.color=#eff0f1\n",
        "KvSample/KvSample.svg": b"<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\"/>",
        "KvSample/KvSample.colors": b"[WM]\nactiveBackground=231,232,235\nactiveForeground=0,0,0\n",
    }
    write_zip(out_dir / "pos_kvantum.zip", kv_files, [])
    write_tar(out_dir / "pos_kvantum.tar.gz", "w:gz", kv_files, [])

    # WO-M75: Negative Kvantum bundles (smuggled DLL & traversal .kvconfig)
    kv_bad_dll = dict(kv_files)
    kv_bad_dll["KvSample/evil.dll"] = b"MZ\x90\x00"
    write_zip(out_dir / "neg_kvantum_dll.zip", kv_bad_dll, [])
    write_tar(out_dir / "neg_kvantum_trav.tar.gz", "w:gz",
              {"../evil.kvconfig": b"[%General]\n"}, [])

    print(f"[M72_FIXTURES] Generated 18 test archives in {out_dir}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print(f"Usage: {sys.argv[0]} <out_dir>", file=sys.stderr)
        sys.exit(2)
    generate_all(Path(sys.argv[1]).resolve())
