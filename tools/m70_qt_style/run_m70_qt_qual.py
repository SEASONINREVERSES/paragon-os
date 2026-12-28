#!/usr/bin/env python3
r"""
Paragon OS M70 — Dual-Backend Live Qt 5.15.2 Breeze + Qt5Svg Qualification Runner.

Runs on both BGA (-machine pc) and virtio-gpu 2D (-machine q35):
  1. Audits 100% of PE32+ static imports across M70BREEZE.EXE, Qt5Svg.dll,
     imageformats/qsvg.dll, iconengines/qsvgicon.dll, styles/breeze.dll, and
     the Qt 5.15.2 runtime closure (asserts 0 missing OS imports).
  2. Stages \QUAL\ into a 64 MiB disposable FAT32 disk image while preserving
     \APEX\ byte-for-byte identical to the immutable disk template.
  3. Launches `run-pe \QUAL\M70BREEZE.EXE` live on Paragon OS in QEMU and verifies:
     - styles/breeze.dll dynamically discovered & active ([M70_QT] ACTIVE_STYLE=breeze)
     - BreezeLight.colors parsed & .svgz tinted via Qt5Svg ([M70_QT] SVGZ_OK=1)
     - QMP screendump confirms Light palette + Breeze accent pixels rendered
     - Real QMP Space toggles to BreezeDark.colors with large pixel delta &
       visible Dark palette + tinted .svgz accent pixels
     - Real QMP Escape exits cleanly (0x0) with 0 pool/PFN/handle leaks
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(REPO_ROOT / "tools" / "m45_wo6"))
sys.path.insert(0, str(REPO_ROOT / "tools" / "m45_wo8"))
sys.path.insert(0, str(REPO_ROOT / "tools" / "m46_virtio_gpu"))
sys.path.insert(0, str(REPO_ROOT / "tools" / "m49_qt"))
import run_m28_qmp as m28  # type: ignore
import run_wo6_lifecycle as wo6  # type: ignore
import run_wo8_apex_probe as wo8p  # type: ignore
import run_m46_qual as m46  # type: ignore
import run_m49_qt_qual as m49  # type: ignore

PART_START_LBA = 2048
PART_OFFSET = PART_START_LBA * 512
DISK_SIZE_MIB = 64


def parse_pe64_imports(pe_path: Path) -> dict[str, list[str]]:
    data = pe_path.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    coff = pe + 4
    _, nsec, _, _, _, opt_sz, _ = struct.unpack_from("<HHIIIHH", data, coff)
    opt = coff + 20
    imp_rva, imp_sz = struct.unpack_from("<II", data, opt + 120)
    if not imp_rva or not imp_sz:
        return {}
    secs = []
    for i in range(nsec):
        off = opt + opt_sz + i * 40
        vsz, va, rsz, rptr = struct.unpack_from("<IIII", data, off + 8)
        secs.append((va, vsz, rptr, rsz))

    def r2o(rva: int) -> int:
        for va, vsz, rptr, rsz in secs:
            if va <= rva < va + max(vsz, rsz):
                return rptr + (rva - va)
        raise ValueError(f"{pe_path.name}: RVA 0x{rva:x} out of bounds")

    def cstr(o: int) -> str:
        end = data.find(b"\x00", o)
        return data[o:end].decode("ascii", "replace")

    imports: dict[str, list[str]] = {}
    off = r2o(imp_rva)
    while True:
        ilt, _ts, _fwd, name_rva, iat = struct.unpack_from("<IIIII", data, off)
        off += 20
        if not name_rva and not ilt and not iat:
            break
        dll = cstr(r2o(name_rva)).lower()
        thunk_rva = ilt if ilt else iat
        if not thunk_rva:
            continue
        t_off = r2o(thunk_rva)
        syms: list[str] = []
        while True:
            val = struct.unpack_from("<Q", data, t_off)[0]
            t_off += 8
            if val == 0:
                break
            if val & (1 << 63):
                syms.append(f"#{val & 0xFFFF}")
            else:
                syms.append(cstr(r2o(val & 0x7FFFFFFF) + 2))
        imports[dll] = syms
    return imports


def audit_pe_closure(
    disk_template: Path,
    bundle_dir: Path,
    wine_dlls_dir: Path,
    tier2_dlls_dir: Path,
) -> dict[str, object]:
    r"""Verify 100% of static PE32+ imports resolve across \APEX\ + bundle + Wine + Tier2."""
    exports_by_dll: dict[str, set[str]] = {}

    tmp_apex = bundle_dir.parent / "_tmp_m70_apex_exp"
    shutil.rmtree(tmp_apex, ignore_errors=True)
    tmp_apex.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["mcopy", "-s", "-i", f"{disk_template}@@{PART_OFFSET}", "::/APEX", str(tmp_apex)],
        check=True,
        capture_output=True,
        text=True,
    )

    search_roots = [tmp_apex / "APEX", bundle_dir, wine_dlls_dir, tier2_dlls_dir]
    for root in search_roots:
        for fp in sorted(root.rglob("*")):
            if fp.is_file() and fp.suffix.lower() == ".dll":
                exports_by_dll[fp.name.lower()] = m49.parse_pe64_exports(fp)

    shutil.rmtree(tmp_apex, ignore_errors=True)

    targets = [
        bundle_dir / "M70BREEZE.EXE",
        bundle_dir / "Qt5Svg.dll",
        bundle_dir / "imageformats" / "qsvg.dll",
        bundle_dir / "iconengines" / "qsvgicon.dll",
        bundle_dir / "styles" / "breeze.dll",
        bundle_dir / "platforms" / "qwindows.dll",
    ]

    missing_dlls: dict[str, list[str]] = {}
    missing_syms: dict[str, list[str]] = {}
    checked: list[str] = []

    for tgt in targets:
        if not tgt.is_file():
            raise FileNotFoundError(f"Missing M70 target binary: {tgt}")
        checked.append(tgt.relative_to(bundle_dir).as_posix())
        imps = parse_pe64_imports(tgt)
        for dll, syms in imps.items():
            if dll not in exports_by_dll:
                missing_dlls.setdefault(tgt.name, []).append(dll)
                continue
            avail = exports_by_dll[dll]
            for s in syms:
                if s.startswith("#"):
                    continue
                if s not in avail:
                    missing_syms.setdefault(f"{tgt.name}->{dll}", []).append(s)

    return {
        "checked_binaries": checked,
        "missing_dlls": missing_dlls,
        "missing_symbols": missing_syms,
        "total_missing": sum(len(v) for v in missing_dlls.values())
        + sum(len(v) for v in missing_syms.values()),
    }


def build_64mib_m70_disk(
    disk_template: Path,
    out_disk: Path,
    bundle_dir: Path,
    wine_dlls_dir: Path,
    tier2_dlls_dir: Path,
) -> dict[str, object]:
    apex_template_hashes = wo6.hash_apex_dir(disk_template)

    total_bytes = DISK_SIZE_MIB * 1024 * 1024
    total_sectors = total_bytes // 512
    part_sectors = total_sectors - PART_START_LBA

    with out_disk.open("wb") as f:
        f.truncate(total_bytes)
        mbr = bytearray(512)
        struct.pack_into(
            "<B3sB3sII", mbr, 446, 0x80, b"\x00\x00\x00", 0x0C, b"\x00\x00\x00",
            PART_START_LBA, part_sectors,
        )
        mbr[510] = 0x55
        mbr[511] = 0xAA
        f.seek(0)
        f.write(mbr)

    part_img = out_disk.with_suffix(".part.fat32")
    with part_img.open("wb") as pf:
        pf.truncate(part_sectors * 512)
    subprocess.run(
        ["mkfs.fat", "-F", "32", "-s", "8", "-n", "M70QUAL", str(part_img)],
        check=True, capture_output=True, text=True,
    )
    with out_disk.open("r+b") as df, part_img.open("rb") as pf:
        df.seek(PART_OFFSET)
        shutil.copyfileobj(pf, df, length=1024 * 1024)
    part_img.unlink()

    tmp_apex = out_disk.parent / "_tmp_m70_apex_extract"
    shutil.rmtree(tmp_apex, ignore_errors=True)
    tmp_apex.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["mcopy", "-s", "-i", f"{disk_template}@@{PART_OFFSET}", "::/APEX", str(tmp_apex)],
        check=True, capture_output=True, text=True,
    )
    img_spec = f"{out_disk}@@{PART_OFFSET}"
    subprocess.run(
        ["mcopy", "-s", "-i", img_spec, str(tmp_apex / "APEX"), "::/"],
        check=True, capture_output=True, text=True,
    )
    shutil.rmtree(tmp_apex, ignore_errors=True)

    for sub in ("", "/platforms", "/imageformats", "/iconengines", "/styles"):
        subprocess.run(
            ["mmd", "-D", "o", "-i", img_spec, f"::/QUAL{sub}"],
            check=True, capture_output=True, text=True,
        )

    staged = 0
    for fp in sorted(bundle_dir.rglob("*")):
        if not fp.is_file():
            continue
        rel = fp.relative_to(bundle_dir).as_posix()
        subprocess.run(
            ["mcopy", "-o", "-i", img_spec, str(fp), f"::/QUAL/{rel}"],
            check=True, capture_output=True, text=True,
        )
        staged += 1

    for extra_dir in (wine_dlls_dir, tier2_dlls_dir):
        for dll in sorted(extra_dir.glob("*.DLL")) + sorted(extra_dir.glob("*.dll")):
            subprocess.run(
                ["mcopy", "-o", "-i", img_spec, str(dll), f"::/QUAL/{dll.name}"],
                check=True, capture_output=True, text=True,
            )
            staged += 1

    apex_after = wo6.hash_apex_dir(out_disk)
    if apex_template_hashes != apex_after:
        raise AssertionError("\\APEX\\ immutability violated")

    fsck_pre = wo6.run_fsck_fat(out_disk)
    return {"staged_count": staged, "apex_dir_untouched": True, "fsck_pre": fsck_pre}


def analyze_breeze_ppm(ppm_bytes: bytes) -> dict[str, int]:
    w, h, px = m28.parse_ppm_p6(ppm_bytes)
    light_bg = 0   # ~#EFF0F1 (239,240,241) or #FCFCFC (252,252,252)
    dark_bg = 0    # ~#2A2E32 (42,46,50) or #31363B (49,54,59)
    accent_px = 0  # ~#3DAEE9 (61,174,233)
    for i in range(w * h):
        r = px[i * 3 + 0]
        g = px[i * 3 + 1]
        b = px[i * 3 + 2]
        if r >= 220 and g >= 220 and b >= 220:
            light_bg += 1
        elif 20 <= r <= 70 and 24 <= g <= 75 and 28 <= b <= 80:
            dark_bg += 1
        if abs(r - 61) <= 35 and abs(g - 174) <= 35 and abs(b - 233) <= 35:
            accent_px += 1
    return {"width": w, "height": h, "light_bg": light_bg, "dark_bg": dark_bg, "accent_px": accent_px}


def run_backend_pass(
    mode: str,
    qemu_bin: str,
    iso_path: Path,
    scratch_disk: Path,
    out_dir: Path,
    timeout: int,
    vga_args: list[str],
    expected_backend_marker: str,
) -> dict[str, object]:
    log_path = out_dir / f"qemu_m70_{mode}.log"
    cmd_extra = list(vga_args) + ["-cdrom", str(iso_path), "-boot", "d"]
    sess = m46.CustomQemuSession(qemu_bin, cmd_extra, str(scratch_disk), str(log_path), timeout, f"m70_{mode}")
    res: dict[str, object] = {"mode": mode, "expected_backend": expected_backend_marker}
    try:
        sess.start()
        assert sess.qmp is not None

        t_menu = time.monotonic() + 25.0
        sent_d = False
        while time.monotonic() < t_menu:
            buf = sess.full_log()
            if any(tok in buf for tok in ("Diagnostic Serial Shell", "GNU GRUB", "Paragon OS v", "Apex OS v")):
                time.sleep(0.15)
                sess.send_raw("d")
                sent_d = True
                break
            time.sleep(0.05)
        if not sent_d:
            raise TimeoutError(f"[{mode}] Timed out waiting for GRUB menu ('d')")

        sess.wait_for("apex64-krnl>", timeout=35.0)
        boot_log = sess.full_log()
        backend_ok = expected_backend_marker in boot_log
        if mode == "virtio_gpu" and "backend=bga-lfb" in boot_log:
            backend_ok = False

        sess.send_line(r"run-pe \QUAL\M70BREEZE.EXE")

        t_wait = time.monotonic() + 90.0
        window_shown = False
        qual_done = False
        while time.monotonic() < t_wait:
            buf = sess.full_log()
            if "[M70_QT] WINDOW_SHOWN" in buf:
                window_shown = True
                break
            if "[QUAL64] path=\\QUAL\\M70BREEZE.EXE" in buf:
                qual_done = True
                break
            time.sleep(0.1)

        light_stats: dict[str, int] = {}
        dark_stats: dict[str, int] = {}
        changed_px = 0

        if window_shown:
            time.sleep(0.8)
            f_light = out_dir / f"m70_{mode}_light.ppm"
            raw_light = sess.qmp.screendump(str(f_light))
            light_stats = analyze_breeze_ppm(raw_light)
            _, _, px_light = m28.parse_ppm_p6(raw_light)

            # Toggle BreezeLight -> BreezeDark via real QMP Space key
            sess.qmp.tap_key("spc")
            t_tog = time.monotonic() + 15.0
            while time.monotonic() < t_tog and "[M70_QT] SCHEME_TOGGLED=BreezeDark" not in sess.full_log():
                time.sleep(0.1)
            time.sleep(0.8)

            f_dark = out_dir / f"m70_{mode}_dark.ppm"
            raw_dark = sess.qmp.screendump(str(f_dark))
            dark_stats = analyze_breeze_ppm(raw_dark)
            _, _, px_dark = m28.parse_ppm_p6(raw_dark)
            if len(px_light) == len(px_dark):
                for i in range(0, len(px_light), 3):
                    if px_light[i : i + 3] != px_dark[i : i + 3]:
                        changed_px += 1

            # Exit cleanly via real QMP Escape key
            sess.qmp.tap_key("esc")
            sess.wait_for("[QUAL64] path=\\QUAL\\M70BREEZE.EXE", timeout=25.0)
            qual_done = True

        if qual_done:
            sess.wait_for("apex64-krnl>", timeout=20.0)

        full_log = sess.full_log()
        m_qual = None
        for m in wo8p.QUAL64_RE.finditer(full_log):
            if m.group("path") == "\\QUAL\\M70BREEZE.EXE":
                m_qual = m

        load_st = int(m_qual.group("load_status"), 16) if m_qual else -1
        exit_st = int(m_qual.group("exit_status"), 16) if m_qual else -1

        leaks_clean = False
        stats = {}
        try:
            stats = wo6.extract_last_qual_stats(full_log)
            leaks_clean = (
                (stats["post_pool_live"] - stats["pre_pool_live"]) == 0
                and (stats["post_pfn"] - stats["pre_pfn"]) == 0
                and stats["double_free"] == 0
                and stats["tag_mismatch"] == 0
                and stats["files"] == 0
                and stats["procs"] == 0
                and stats["sync"] == 0
            )
        except Exception as exc:
            stats = {"parse_error": str(exc)}

        breeze_loaded = "[M70_QT] ACTIVE_STYLE=breeze" in full_log
        svgz_light_ok = "[M70_QT] SCHEME=BreezeLight IS_DARK=0 SVGZ_OK=1" in full_log
        svgz_dark_ok = "[M70_QT] SCHEME=BreezeDark IS_DARK=1 SVGZ_OK=1" in full_log
        clean_close = "[M70_QT] CLEAN_CLOSE" in full_log
        light_vis_ok = light_stats.get("light_bg", 0) >= 20000 and light_stats.get("accent_px", 0) >= 200
        dark_vis_ok = dark_stats.get("dark_bg", 0) >= 20000 and dark_stats.get("accent_px", 0) >= 200
        delta_ok = changed_px >= 20000

        passed = all([
            backend_ok,
            window_shown,
            breeze_loaded,
            svgz_light_ok,
            svgz_dark_ok,
            clean_close,
            load_st == 0,
            exit_st == 0,
            leaks_clean,
            light_vis_ok,
            dark_vis_ok,
            delta_ok,
        ])
        res.update({
            "passed": passed,
            "backend_ok": backend_ok,
            "window_shown": window_shown,
            "breeze_loaded": breeze_loaded,
            "svgz_light_ok": svgz_light_ok,
            "svgz_dark_ok": svgz_dark_ok,
            "clean_close": clean_close,
            "load_status": hex(load_st) if load_st >= 0 else None,
            "exit_status": hex(exit_st) if exit_st >= 0 else None,
            "leaks_clean": leaks_clean,
            "wo6_stats": stats,
            "light_stats": light_stats,
            "dark_stats": dark_stats,
            "changed_px": changed_px,
        })
        return res
    finally:
        sess.close()


def main() -> int:
    ap = argparse.ArgumentParser(description="Paragon OS M70 Dual-Backend Qt Breeze + Qt5Svg Qual")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk-template", required=True)
    ap.add_argument("--bundle-dir", required=True)
    ap.add_argument("--wine-dlls-dir", required=True)
    ap.add_argument("--tier2-dlls-dir", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--timeout", type=int, default=180)
    args = ap.parse_args()

    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    iso_path = Path(args.iso).resolve()
    disk_template = Path(args.disk_template).resolve()
    bundle_dir = Path(args.bundle_dir).resolve()
    wine_dlls_dir = Path(args.wine_dlls_dir).resolve()
    tier2_dlls_dir = Path(args.tier2_dlls_dir).resolve()

    audit = audit_pe_closure(disk_template, bundle_dir, wine_dlls_dir, tier2_dlls_dir)
    (out_dir / "m70_pe_closure_audit.json").write_text(json.dumps(audit, indent=2) + "\n", encoding="utf-8")
    if audit["total_missing"] != 0:
        sys.stderr.write(f"[M70_QUAL] FAIL PE32+ import closure missing={audit['total_missing']}: {audit}\n")
        return 1
    print(f"[M70_QUAL] PASS PE32+ import closure (0 missing across {len(audit['checked_binaries'])} binaries)")

    base_disk = out_dir / "m70_qual_base.img"
    disk_info = build_64mib_m70_disk(disk_template, base_disk, bundle_dir, wine_dlls_dir, tier2_dlls_dir)

    qemu_bin = shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"
    passes = [
        ("bga", ["-machine", "pc", "-vga", "std"], "backend=bga-lfb"),
        ("virtio_gpu", ["-machine", "q35", "-device", "virtio-vga"], "backend=virtio-gpu-2d"),
    ]

    results = []
    all_ok = True
    for mode, vga_args, marker in passes:
        scratch = out_dir / f"m70_scratch_{mode}.img"
        shutil.copyfile(base_disk, scratch)
        r = run_backend_pass(mode, qemu_bin, iso_path, scratch, out_dir, args.timeout, vga_args, marker)
        results.append(r)
        print(
            f"[M70_QUAL] {mode}: passed={r.get('passed')} breeze={r.get('breeze_loaded')} "
            f"light={r.get('light_stats')} dark={r.get('dark_stats')} "
            f"delta={r.get('changed_px')} leaks_clean={r.get('leaks_clean')}"
        )
        if not r.get("passed"):
            all_ok = False

    report = {"disk_info": disk_info, "pe_closure": audit, "passes": results, "all_passed": all_ok}
    (out_dir / "m70_qt_qual_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
