#!/usr/bin/env python3
"""
Paragon OS M70 — Deterministic Curated breeze-icons Stager & FAT32 Symlink Flattener.

Reads the SHA-256-verified upstream KDE breeze-icons 5.116.0 tarball, selects
a High-DPI curated subset covering desktop, panel, launcher, system-tray,
file manager, settings, status, and standard action icons (Light + Dark)
within the <= 8 MiB on-disk budget, flattens all POSIX symlinks into
deterministic aliases.map tables (zero symlinks on FAT32), and verifies
Build 1 == Build 2 SHA-256 reproducibility.
"""

from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import json
import os
import posixpath
import shutil
import tarfile
import tempfile
from pathlib import Path

BREEZE_ICONS_VERSION = "5.116.0"
BREEZE_ICONS_SHA256 = "bd41fad0135606ce0a00a395aaf88cb0a7989f998cfb44cd6e0b777fb75bf3d2"
MAX_BUDGET_BYTES = 8 * 1024 * 1024  # 8 MiB hard cap per WO-M70

# High-DPI SVG tiers (higher-res SVGs downscale cleanly across 96/120/144/192 DPI)
CURATED_SUBDIRS = {
    "icons": [
        "actions/22",
        "actions/32",
        "apps/32",
        "categories/32",
        "devices/22",
        "devices/64",
        "mimetypes/64",
        "places/22",
        "places/64",
        "preferences/32",
        "status/22",
        "status/64",
    ],
    "icons-dark": [
        "actions/22",
        "actions/32",
        "apps/22",
        "apps/32",
        "devices/22",
        "places/22",
        "status/22",
    ],
}

TOP_FILES = ("index.theme", "LICENSE", "AUTHORS")
ROOT_LICENSE_FILES = ("COPYING.LIB", "COPYING-ICONS")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def is_selected_path(theme: str, rel: str) -> bool:
    if rel in TOP_FILES:
        return True
    for prefix in CURATED_SUBDIRS.get(theme, []):
        if rel.startswith(prefix + "/") and (rel.endswith(".svg") or rel.endswith(".svgz")):
            return True
    return False


def stage_once(tarball: Path, out_dir: Path, epoch: int) -> dict:
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # First pass: index all regular files and symlinks inside tarball
    reg_files: dict[str, bytes] = {}
    symlinks: dict[str, str] = {}
    root_licenses: dict[str, bytes] = {}

    with tarfile.open(tarball, "r:xz") as tf:
        for m in tf.getmembers():
            parts = m.name.split("/")
            if len(parts) < 2:
                continue
            sub = "/".join(parts[1:])
            if len(parts) == 2 and parts[1] in ROOT_LICENSE_FILES and m.isfile():
                fobj = tf.extractfile(m)
                if fobj is not None:
                    root_licenses[parts[1]] = fobj.read()
                continue
            theme = parts[1]
            if theme not in CURATED_SUBDIRS or len(parts) < 3:
                continue
            rel = "/".join(parts[2:])
            key = f"{theme}/{rel}"
            if m.isfile():
                fobj = tf.extractfile(m)
                if fobj is not None:
                    reg_files[key] = fobj.read()
            elif m.issym():
                symlinks[key] = m.linkname

    def resolve_symlink(full_key: str, max_hops: int = 12) -> str | None:
        cur = full_key
        for _ in range(max_hops):
            if cur in reg_files:
                return cur
            if cur not in symlinks:
                return None
            target = symlinks[cur]
            base_dir = posixpath.dirname(cur)
            nxt = posixpath.normpath(posixpath.join(base_dir, target))
            if nxt.startswith("../") or nxt == "..":
                return None
            cur = nxt
        return cur if cur in reg_files else None

    staged_files: dict[str, bytes] = {}
    alias_maps: dict[str, list[tuple[str, str]]] = {"icons": [], "icons-dark": []}
    copied_fallback_targets = 0

    for fname, data in sorted(root_licenses.items()):
        staged_files[fname] = data

    # Stage selected regular files first
    for key in sorted(reg_files.keys()):
        theme, rel = key.split("/", 1)
        if is_selected_path(theme, rel):
            out_theme = "breeze" if theme == "icons" else "breeze-dark"
            staged_files[f"{out_theme}/{rel}"] = reg_files[key]

    # Flatten selected symlinks into aliases.map (or copy target if target was outside subset)
    for key in sorted(symlinks.keys()):
        theme, rel = key.split("/", 1)
        if not is_selected_path(theme, rel):
            continue
        resolved = resolve_symlink(key)
        if resolved is None:
            continue
        res_theme, res_rel = resolved.split("/", 1)
        out_theme = "breeze" if theme == "icons" else "breeze-dark"
        res_out_theme = "breeze" if res_theme == "icons" else "breeze-dark"
        res_staged_key = f"{res_out_theme}/{res_rel}"
        if res_theme == theme and res_staged_key in staged_files:
            alias_maps[theme].append((rel, res_rel))
        else:
            # Target lives outside curated subdirs (or cross-theme): materialize real file for FAT32
            staged_files[f"{out_theme}/{rel}"] = reg_files[resolved]
            copied_fallback_targets += 1

    # Emit deterministic aliases.map per theme
    for theme in ("icons", "icons-dark"):
        out_theme = "breeze" if theme == "icons" else "breeze-dark"
        lines = ["# Paragon OS M70 FAT32-flattened icon symlink aliases (alias<TAB>target)\n"]
        for alias_rel, target_rel in sorted(alias_maps[theme]):
            lines.append(f"{alias_rel}\t{target_rel}\n")
        staged_files[f"{out_theme}/aliases.map"] = "".join(lines).encode("utf-8")

    # Write staged tree (zero symlinks)
    total_bytes = 0
    for rel_path in sorted(staged_files.keys()):
        data = staged_files[rel_path]
        dst = out_dir / rel_path
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(data)
        total_bytes += len(data)

    # Also build deterministic .tar.gz archive for reproducibility hashing & packaging
    bundle_tgz = out_dir.parent / f"{out_dir.name}.tar.gz"
    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, mtime=epoch, compresslevel=6) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tf:
            for rel_path in sorted(staged_files.keys()):
                data = staged_files[rel_path]
                ti = tarfile.TarInfo(name=f"breeze-icons/{rel_path}")
                ti.size = len(data)
                ti.mtime = epoch
                ti.mode = 0o644
                ti.uid = 0
                ti.gid = 0
                ti.uname = "root"
                ti.gname = "root"
                tf.addfile(ti, io.BytesIO(data))
    bundle_tgz.write_bytes(buf.getvalue())

    return {
        "version": BREEZE_ICONS_VERSION,
        "upstream_sha256": BREEZE_ICONS_SHA256,
        "staged_file_count": len(staged_files),
        "light_aliases": len(alias_maps["icons"]),
        "dark_aliases": len(alias_maps["icons-dark"]),
        "materialized_cross_targets": copied_fallback_targets,
        "total_uncompressed_bytes": total_bytes,
        "total_uncompressed_mib": round(total_bytes / (1024 * 1024), 3),
        "budget_mib": round(MAX_BUDGET_BYTES / (1024 * 1024), 3),
        "bundle_tar_gz": str(bundle_tgz),
        "bundle_tar_gz_bytes": bundle_tgz.stat().st_size,
        "bundle_tar_gz_sha256": sha256_file(bundle_tgz),
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Stage curated FAT32-safe breeze-icons subset")
    ap.add_argument("--tarball", required=True, help="Path to breeze-icons-5.116.0.tar.xz")
    ap.add_argument("--out-dir", required=True, help="Output directory for staged icons")
    ap.add_argument("--skip-repro", action="store_true", help="Skip Build 1 == Build 2 double-run")
    args = ap.parse_args()

    tarball = Path(args.tarball).resolve()
    if not tarball.is_file():
        raise FileNotFoundError(f"Missing tarball: {tarball}")
    actual_sha = sha256_file(tarball)
    if actual_sha != BREEZE_ICONS_SHA256:
        raise ValueError(f"SHA-256 mismatch for {tarball}: got {actual_sha}, expected {BREEZE_ICONS_SHA256}")

    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", "1735257600"))
    out_dir = Path(args.out_dir).resolve()

    res1 = stage_once(tarball, out_dir, epoch)
    if res1["total_uncompressed_bytes"] > MAX_BUDGET_BYTES:
        raise RuntimeError(
            f"Icon budget exceeded: {res1['total_uncompressed_bytes']} B > {MAX_BUDGET_BYTES} B"
        )

    # Assert zero symlinks on disk
    for p in out_dir.rglob("*"):
        if p.is_symlink():
            raise RuntimeError(f"FAT32 violation: symlink remained in output: {p}")

    repro_verified = False
    if not args.skip_repro:
        with tempfile.TemporaryDirectory(prefix="m70_icons_b2_") as td:
            res2 = stage_once(tarball, Path(td) / "b2", epoch)
            if res1["bundle_tar_gz_sha256"] != res2["bundle_tar_gz_sha256"]:
                raise RuntimeError(
                    f"Build 1 != Build 2 SHA-256: {res1['bundle_tar_gz_sha256']} != {res2['bundle_tar_gz_sha256']}"
                )
            repro_verified = True

    res1["repro_build1_eq_build2"] = repro_verified
    manifest_path = out_dir.parent / "m70_breeze_icons_manifest.json"
    manifest_path.write_text(json.dumps(res1, indent=2) + "\n", encoding="utf-8")

    print(
        f"[M70_ICONS] PASS files={res1['staged_file_count']} "
        f"aliases={res1['light_aliases'] + res1['dark_aliases']} "
        f"size={res1['total_uncompressed_mib']:.2f}/{res1['budget_mib']:.2f} MiB "
        f"repro={repro_verified} sha256={res1['bundle_tar_gz_sha256'][:16]}..."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
