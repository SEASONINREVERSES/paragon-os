#!/usr/bin/env python3
"""
Paragon OS Milestone 68.1 — Deterministic Install Payload Container Builder.

Generates:
  - PARAGON.PKG : Uncompressed, 4 KiB-aligned deterministic payload archive
  - INSTALL.MAN : Canonical ASCII manifest listing every destination path,
                  target partition (ESP / SYS / BOOT), 4 KiB-aligned offset,
                  exact byte size, and FIPS 180-4 SHA-256 digest.

Both files are bit-for-bit reproducible (Build 1 == Build 2) with zero embedded
timestamps or host-path leakage.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

PKG_MAGIC = b"PRGNPKG1"
PKG_VERSION = 1
PKG_ALIGN = 4096

INSTALLED_GRUB_CFG = """\
serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1
terminal_input console serial
terminal_output console serial
insmod all_video

set timeout=3
set default=0

menuentry "Paragon OS v__VERSION__ (Installed System)" --hotkey=r {
    if [ "$grub_platform" = "efi" ]; then
        set gfxpayload=800x600x32
        multiboot2 /boot/apex_krnl64.elf apex_mode=release
    else
        multiboot /boot/apex_krnl64.elf apex_mode=release
    fi
    boot
}

menuentry "Paragon OS v__VERSION__ (Diagnostic Serial Shell)" --hotkey=d {
    if [ "$grub_platform" = "efi" ]; then
        set gfxpayload=800x600x32
        multiboot2 /boot/apex_krnl64.elf apex_mode=diag
    else
        multiboot /boot/apex_krnl64.elf apex_mode=diag
    fi
    boot
}

menuentry "Paragon OS v__VERSION__ (Verbose Boot / SOS)" --hotkey=s {
    if [ "$grub_platform" = "efi" ]; then
        set gfxpayload=800x600x32
        multiboot2 /boot/apex_krnl64.elf apex_mode=release apex_verbose=1
    else
        multiboot /boot/apex_krnl64.elf apex_mode=release apex_verbose=1
    fi
    boot
}
"""


@dataclass(frozen=True)
class PayloadItem:
    partition: str   # "ESP", "SYS", or "BOOT"
    dest_path: str   # Preserves full VFAT LFN path, e.g. \APEX\QT5\platforms\qwindows.dll
    data: bytes


def _align_up(val: int, align: int = PKG_ALIGN) -> int:
    return (val + align - 1) & ~(align - 1)


def _read_version(repo_root: Path) -> str:
    vp = repo_root / "VERSION"
    if vp.is_file():
        v = vp.read_text(encoding="utf-8").strip()
        if v:
            return v
    return "0.5.4"


def build_package_from_items(
    items: list[PayloadItem],
    out_dir: Path,
    version: str,
) -> dict:
    if not items:
        raise ValueError("Cannot build empty PARAGON.PKG")

    # Deterministic canonical ordering by (partition, dest_path)
    ordered = sorted(items, key=lambda it: (it.partition, it.dest_path.upper(), it.dest_path))

    # Reject duplicate (partition, dest_path)
    seen: set[tuple[str, str]] = set()
    for it in ordered:
        if it.partition not in ("ESP", "SYS", "BOOT"):
            raise ValueError(f"Unsupported partition tag: {it.partition!r}")
        key = (it.partition, it.dest_path.upper())
        if key in seen:
            raise ValueError(f"Duplicate payload entry: {it.partition}:{it.dest_path}")
        seen.add(key)

    # Assign 4 KiB-aligned offsets starting right after the 4 KiB header
    cur_off = PKG_ALIGN
    entry_meta: list[tuple[PayloadItem, int, str]] = []
    for it in ordered:
        digest = hashlib.sha256(it.data).hexdigest()
        entry_meta.append((it, cur_off, digest))
        cur_off += _align_up(max(len(it.data), 1), PKG_ALIGN)

    total_pkg_bytes = cur_off

    # Render canonical ASCII LF manifest
    lines = [
        "# PARAGON_INSTALL_MANIFEST v1",
        f"VERSION={version}",
        "PACKAGE=PARAGON.PKG",
        f"ENTRY_COUNT={len(entry_meta)}",
        f"PACKAGE_BYTES={total_pkg_bytes}",
    ]
    for it, off, digest in entry_meta:
        lines.append(f"FILE|{it.partition}|{it.dest_path}|{off}|{len(it.data)}|{digest}")
    manifest_bytes = ("\n".join(lines) + "\n").encode("ascii")
    manifest_sha256 = hashlib.sha256(manifest_bytes).digest()

    out_dir.mkdir(parents=True, exist_ok=True)
    man_path = out_dir / "INSTALL.MAN"
    pkg_path = out_dir / "PARAGON.PKG"

    man_path.write_bytes(manifest_bytes)

    header = struct.pack(
        "<8sIIIIQ32s",
        PKG_MAGIC,
        PKG_VERSION,
        PKG_ALIGN,
        len(entry_meta),
        PKG_ALIGN,
        total_pkg_bytes,
        manifest_sha256,
    )
    assert len(header) == 64

    pkg_hasher = hashlib.sha256()
    with pkg_path.open("wb") as fp:
        hdr_pad = header + (b"\x00" * (PKG_ALIGN - len(header)))
        fp.write(hdr_pad)
        pkg_hasher.update(hdr_pad)
        for it, off, _digest in entry_meta:
            assert fp.tell() == off
            if it.data:
                fp.write(it.data)
                pkg_hasher.update(it.data)
            pad_len = _align_up(max(len(it.data), 1), PKG_ALIGN) - len(it.data)
            if pad_len > 0:
                pad = b"\x00" * pad_len
                fp.write(pad)
                pkg_hasher.update(pad)
        assert fp.tell() == total_pkg_bytes

    return {
        "version": version,
        "entry_count": len(entry_meta),
        "package_bytes": total_pkg_bytes,
        "manifest_path": str(man_path),
        "package_path": str(pkg_path),
        "manifest_sha256": manifest_sha256.hex(),
        "package_sha256": pkg_hasher.hexdigest(),
    }


def collect_repo_payload(
    repo_root: Path,
    build_dir: Path,
    version: str,
    grub_prefix: Path | None = None,
    grub_core_img: Path | None = None,
    wine_dlls_dir: Path | None = None,
    tier2_dlls_dir: Path | None = None,
    qt_bundle_dir: Path | None = None,
    efi_bootx64: Path | None = None,
    ux_bundle_dir: Path | None = None,
) -> list[PayloadItem]:
    items: list[PayloadItem] = []

    # 1. Kernel ELF (required)
    kernel_elf = build_dir / "apex_krnl64.elf"
    if not kernel_elf.is_file():
        raise FileNotFoundError(f"Missing kernel ELF: {kernel_elf}")
    items.append(PayloadItem("SYS", "\\boot\\apex_krnl64.elf", kernel_elf.read_bytes()))

    # 2. Installed-disk grub.cfg template (both BIOS & UEFI)
    grub_cfg_bytes = INSTALLED_GRUB_CFG.replace("__VERSION__", version).encode("ascii")
    items.append(PayloadItem("SYS", "\\boot\\grub\\grub.cfg", grub_cfg_bytes))

    # 3. Release payload manifest files from build_dir (core OS + 11 locked DLLs + tools + hive)
    manifest_json = repo_root / "tools" / "release_payload_manifest.json"
    if manifest_json.is_file():
        pm = json.loads(manifest_json.read_text(encoding="utf-8"))
        for fname in pm.get("release_disk_files", []):
            cand = build_dir / fname
            if not cand.is_file():
                cand = build_dir / fname.lower()
            if cand.is_file():
                items.append(PayloadItem("SYS", f"\\APEX\\{fname.upper()}", cand.read_bytes()))

    # 4. Additional Paragon OS desktop/logon/OOBE/media assets when present in build_dir
    extra_sys = [
        "WINLOGON.EXE",
        "PRGNDESK.EXE",
        "OOBE.EXE",
        "KLOG.EXE",
        "FONTS.PAK",
        "ICONS.PAK",
    ]
    existing_sys = {it.dest_path.upper() for it in items if it.partition == "SYS"}
    for fname in extra_sys:
        dest = f"\\APEX\\{fname}"
        if dest in existing_sys:
            continue
        for cand in (build_dir / fname, build_dir / fname.lower(), repo_root / "assets" / fname.lower()):
            if cand.is_file():
                items.append(PayloadItem("SYS", dest, cand.read_bytes()))
                existing_sys.add(dest)
                break

    # 5. License / attribution notices on SYS
    for lic_name in ("LICENSE", "THIRD_PARTY_LICENSES.md"):
        lp = repo_root / lic_name
        if lp.is_file():
            items.append(PayloadItem("SYS", f"\\APEX\\{lic_name.upper()}", lp.read_bytes()))

    # 6. Optional UEFI BOOTX64.EFI -> ESP partition
    if efi_bootx64 is not None and efi_bootx64.is_file():
        items.append(PayloadItem("ESP", "\\EFI\\BOOT\\BOOTX64.EFI", efi_bootx64.read_bytes()))

    # 7. Optional Legacy BIOS GRUB i386-pc assets -> BOOT partition tag
    if grub_prefix is not None:
        i386_dir = grub_prefix / "lib" / "grub" / "i386-pc"
        if i386_dir.is_dir():
            boot_img = i386_dir / "boot.img"
            if boot_img.is_file():
                items.append(PayloadItem("BOOT", "\\boot\\grub\\i386-pc\\boot.img", boot_img.read_bytes()))
            if grub_core_img is not None and grub_core_img.is_file():
                items.append(PayloadItem("BOOT", "\\boot\\grub\\i386-pc\\core.img", grub_core_img.read_bytes()))
            for mod in sorted(i386_dir.glob("*.mod")):
                items.append(PayloadItem("BOOT", f"\\boot\\grub\\i386-pc\\{mod.name}", mod.read_bytes()))

    # 8. Optional Integrated Runtime Tier (\APEX\QT5\* preserving VFAT LFN paths)
    def _add_tree(root_dir: Path | None, dest_prefix: str) -> None:
        if root_dir is None or not root_dir.is_dir():
            return
        for p in sorted(root_dir.rglob("*")):
            if p.is_file():
                rel = p.relative_to(root_dir).as_posix().replace("/", "\\")
                dest = f"{dest_prefix}\\{rel}"
                if dest.upper() not in existing_sys:
                    items.append(PayloadItem("SYS", dest, p.read_bytes()))
                    existing_sys.add(dest.upper())

    # 7b. M73 Paragon UX static assets (apps.json, panels.default.json, .colors, SVG wallpapers)
    _add_tree(repo_root / "assets" / "config", "\\APEX\\CONFIG")
    _add_tree(repo_root / "assets" / "themes" / "colors", "\\APEX\\PARAGON\\THEMES\\COLORS")
    _add_tree(repo_root / "assets" / "wallpapers", "\\APEX\\PARAGON\\WALLPAPERS")

    _add_tree(wine_dlls_dir, "\\APEX\\QT5")
    _add_tree(tier2_dlls_dir, "\\APEX\\QT5")
    _add_tree(qt_bundle_dir, "\\APEX\\QT5")
    if ux_bundle_dir is not None and ux_bundle_dir.is_dir():
        for exe_name in ("PARAGONSHELL.EXE", "PARAGONSET.EXE", "PRGNMON.EXE"):
            ep = ux_bundle_dir / exe_name
            if ep.is_file():
                dest = f"\\APEX\\{exe_name}"
                if dest.upper() not in existing_sys:
                    items.append(PayloadItem("SYS", dest, ep.read_bytes()))
                    existing_sys.add(dest.upper())
        _add_tree(ux_bundle_dir, "\\APEX\\QT5")

    return items


def run_self_test() -> int:
    """WO-M68.1 clean double-build determinism check (Build 1 == Build 2)."""
    synthetic = [
        PayloadItem("SYS", "\\boot\\apex_krnl64.elf", b"\x7fELF" + b"KRNL" * 1024),
        PayloadItem("SYS", "\\APEX\\SYSTEM.HIV", b"regf" + b"\x11\x22\x33\x44" * 512),
        PayloadItem("SYS", "\\APEX\\QT5\\platforms\\qwindows.dll", b"MZ" + b"QWIN" * 777),
        PayloadItem("ESP", "\\EFI\\BOOT\\BOOTX64.EFI", b"MZ" + b"UEFI" * 600),
        PayloadItem("BOOT", "\\boot\\grub\\i386-pc\\boot.img", b"\xeb\x63" + b"\x90" * 508 + b"\x55\xaa"),
        PayloadItem("BOOT", "\\boot\\grub\\i386-pc\\core.img", b"GRUBCORE" * 512),
    ]
    with tempfile.TemporaryDirectory(prefix="paragon_m68_1_pkg_st_") as td:
        d1 = Path(td) / "build1"
        d2 = Path(td) / "build2"
        # Pass items in opposite order to verify canonical sorting determinism
        r1 = build_package_from_items(synthetic, d1, "0.5.3")
        r2 = build_package_from_items(list(reversed(synthetic)), d2, "0.5.3")

        assert r1["manifest_sha256"] == r2["manifest_sha256"], "INSTALL.MAN non-deterministic!"
        assert r1["package_sha256"] == r2["package_sha256"], "PARAGON.PKG non-deterministic!"
        assert (d1 / "INSTALL.MAN").read_bytes() == (d2 / "INSTALL.MAN").read_bytes()
        assert (d1 / "PARAGON.PKG").read_bytes() == (d2 / "PARAGON.PKG").read_bytes()
        assert r1["package_bytes"] % PKG_ALIGN == 0
        man_txt = (d1 / "INSTALL.MAN").read_text(encoding="ascii")
        assert "\\APEX\\QT5\\platforms\\qwindows.dll" in man_txt, "LFN path not preserved!"

    print(
        f"[M68_1_MKINSTALLPKG_SELF_TEST] PASS "
        f"(entries={r1['entry_count']} pkg_bytes={r1['package_bytes']} "
        f"build1==build2 sha256={r1['package_sha256'][:16]}...)"
    )
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Build deterministic Paragon OS PARAGON.PKG + INSTALL.MAN")
    ap.add_argument("--repo-root", default=".", help="Paragon OS repository root")
    ap.add_argument("--build-dir", default="build/amd64", help="Build artifacts directory")
    ap.add_argument("--out-dir", default="build/amd64/install_pkg", help="Output directory for PARAGON.PKG + INSTALL.MAN")
    ap.add_argument("--version", default=None, help="Override version string (default: VERSION file)")
    ap.add_argument("--grub-prefix", default=None, help="Optional GRUB 2.14 prefix directory")
    ap.add_argument("--grub-core-img", default=None, help="Optional deterministic GRUB 2.14 i386-pc core.img path")
    ap.add_argument("--efi-bootx64", default=None, help="Optional BOOTX64.EFI path for ESP payload")
    ap.add_argument("--wine-dlls-dir", default=None, help="Optional Wine 10.0 PE64 DLLs directory")
    ap.add_argument("--tier2-dlls-dir", default=None, help="Optional Tier 2 MIT DLLs directory")
    ap.add_argument("--qt-bundle-dir", default=None, help="Optional ICU-free Qt 5.15.2 bundle directory")
    ap.add_argument("--ux-bundle-dir", default=None, help="Optional M73 Paragon UX apps/widgets/Breeze bundle directory")
    ap.add_argument("--self-test", action="store_true", help="Run double-build determinism self-test")
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    repo_root = Path(args.repo_root).resolve()
    version = args.version or _read_version(repo_root)
    items = collect_repo_payload(
        repo_root=repo_root,
        build_dir=Path(args.build_dir).resolve(),
        version=version,
        grub_prefix=Path(args.grub_prefix).resolve() if args.grub_prefix else None,
        grub_core_img=Path(args.grub_core_img).resolve() if args.grub_core_img else None,
        wine_dlls_dir=Path(args.wine_dlls_dir).resolve() if args.wine_dlls_dir else None,
        tier2_dlls_dir=Path(args.tier2_dlls_dir).resolve() if args.tier2_dlls_dir else None,
        qt_bundle_dir=Path(args.qt_bundle_dir).resolve() if args.qt_bundle_dir else None,
        efi_bootx64=Path(args.efi_bootx64).resolve() if args.efi_bootx64 else None,
        ux_bundle_dir=Path(args.ux_bundle_dir).resolve() if args.ux_bundle_dir else None,
    )
    info = build_package_from_items(items, Path(args.out_dir).resolve(), version)
    print(
        f"[M68_1_MKINSTALLPKG] PASS entries={info['entry_count']} "
        f"bytes={info['package_bytes']} pkg_sha256={info['package_sha256'][:16]}..."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
