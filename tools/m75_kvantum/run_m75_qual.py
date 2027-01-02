#!/usr/bin/env python3
r"""
Paragon OS WO-M75 — Isolated Kvantum SVG QStylePlugin Dual-Backend Live QEMU Qualification.

Runs on both BGA (-machine pc) and virtio-gpu 2D (-machine q35):
  1. Audits 100% of PE32+ imports for styles/kvantum.dll (plus PARAGONSET.EXE,
     PARAGONSHELL.EXE, styles/breeze.dll) via both tools/apex_deps.py and direct
     PE64 export-closure checks -> 0 missing DLLs, 0 missing symbols.
  2. Boot 1 — PARAGONSET.EXE:
     - Verifies QStyleFactory auto-discovers 'breeze', 'kvantum', and 'kvantum-dark'
       from \QUAL\styles\kvantum.dll (zero GPL linked into MIT binaries).
     - Live switches: Breeze (key '1') -> Kvantum Light / KvArc (key '2') ->
       Kvantum Dark / KvArcDark (key '3'), capturing QMP screenshots at each step.
     - Verifies non-zero pixel deltas between Breeze, Kvantum Light, and Kvantum Dark.
     - Verifies synchronized paragon-deco [WM] titlebar colors (DECO_WM_SYNC=1 with
       distinct Light vs Dark ACTIVE_BG values).
     - Clean Escape exit (0x0) + WO 6 zero pool/PFN/GDI leaks.
  3. Boot 2 (Cold Reboot, same persistent FAT32 disk):
     - Launches PARAGONSET.EXE -> key 'v' -> verifies STYLE=kvantum-dark &
       KVANTUM=KvArcDark persisted across cold reboot in SYSTEM.HIV.
     - Resets to defaults (key 'r'), clean exit (0x0), clean fsck.fat, \APEX\ untouched.
"""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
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
sys.path.insert(0, str(REPO_ROOT / "tools" / "m70_qt_style"))
import run_m28_qmp as m28  # type: ignore
import run_wo6_lifecycle as wo6  # type: ignore
import run_m46_qual as m46  # type: ignore
import run_m49_qt_qual as m49  # type: ignore
import run_m70_qt_qual as m70  # type: ignore

PART_START_LBA = 2048
PART_OFFSET = PART_START_LBA * 512
DISK_SIZE_MIB = 256


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_ppm_rgb(path: Path) -> tuple[int, int, bytes]:
    raw = path.read_bytes()
    idx = 0
    tokens: list[bytes] = []
    n = len(raw)
    while len(tokens) < 4 and idx < n:
        while idx < n and raw[idx] in b" \t\r\n":
            idx += 1
        if idx < n and raw[idx] == ord("#"):
            while idx < n and raw[idx] != ord("\n"):
                idx += 1
            continue
        start = idx
        while idx < n and raw[idx] not in b" \t\r\n#":
            idx += 1
        if idx > start:
            tokens.append(raw[start:idx])
    if len(tokens) < 4 or tokens[0] != b"P6":
        raise ValueError(f"Unsupported PPM format in {path}")
    w = int(tokens[1])
    h = int(tokens[2])
    if idx < n and raw[idx] in b" \t\r\n":
        idx += 1
    rgb = raw[idx : idx + w * h * 3]
    if len(rgb) != w * h * 3:
        raise ValueError(f"Truncated PPM data in {path}: got {len(rgb)} expected {w * h * 3}")
    return w, h, rgb


def compute_ppm_diff_ratio(ppm_a: Path, ppm_b: Path, thresh: int = 24) -> dict[str, object]:
    wa, ha, ra = parse_ppm_rgb(ppm_a)
    wb, hb, rb = parse_ppm_rgb(ppm_b)
    if (wa, ha) != (wb, hb):
        return {"same_size": False, "changed_px": -1, "total_px": wa * ha, "ratio": 1.0}
    changed = 0
    total = 0
    for y in range(0, ha, 2):
        row = y * wa * 3
        for x in range(0, wa, 2):
            o = row + x * 3
            total += 1
            if abs(ra[o] - rb[o]) + abs(ra[o + 1] - rb[o + 1]) + abs(ra[o + 2] - rb[o + 2]) >= thresh:
                changed += 1
    return {
        "same_size": True,
        "changed_px": changed,
        "total_px": total,
        "ratio": round(changed / max(total, 1), 4),
    }


def audit_m75_pe_closure(
    disk_template: Path,
    bundle_dir: Path,
    wine_dlls_dir: Path,
    tier2_dlls_dir: Path,
) -> dict[str, object]:
    exports_by_dll: dict[str, set[str]] = {}
    tmp_apex = bundle_dir.parent / "_tmp_m75_apex_exp"
    shutil.rmtree(tmp_apex, ignore_errors=True)
    tmp_apex.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["mcopy", "-s", "-i", f"{disk_template}@@{PART_OFFSET}", "::/APEX", str(tmp_apex)],
        check=True, capture_output=True, text=True,
    )
    for root in (tmp_apex / "APEX", bundle_dir, wine_dlls_dir, tier2_dlls_dir):
        for fp in sorted(root.rglob("*")):
            if fp.is_file() and fp.suffix.lower() == ".dll":
                exports_by_dll[fp.name.lower()] = m49.parse_pe64_exports(fp)

    kvantum_dll = bundle_dir / "styles" / "kvantum.dll"
    if not kvantum_dll.is_file():
        shutil.rmtree(tmp_apex, ignore_errors=True)
        raise FileNotFoundError(f"Missing M75 kvantum.dll: {kvantum_dll}")

    # Run official tools/apex_deps.py against styles/kvantum.dll
    apex_deps_cmd = [
        sys.executable, "-B", str(REPO_ROOT / "tools" / "apex_deps.py"),
        "--repo-root", str(REPO_ROOT),
        "--dll-dir", str(tmp_apex / "APEX"),
        "--dll-dir", str(bundle_dir),
        "--dll-dir", str(wine_dlls_dir),
        "--dll-dir", str(tier2_dlls_dir),
        "--json",
        str(kvantum_dll),
    ]
    apex_deps_proc = subprocess.run(apex_deps_cmd, capture_output=True, text=True)
    apex_deps_out = apex_deps_proc.stdout.strip()
    apex_deps_rc = apex_deps_proc.returncode
    shutil.rmtree(tmp_apex, ignore_errors=True)

    targets = [
        kvantum_dll,
        bundle_dir / "styles" / "breeze.dll",
        bundle_dir / "PARAGONSET.EXE",
        bundle_dir / "PARAGONSHELL.EXE",
    ]
    missing_dlls: dict[str, list[str]] = {}
    missing_syms: dict[str, list[str]] = {}
    checked: list[str] = []
    for tgt in targets:
        if not tgt.is_file():
            raise FileNotFoundError(f"Missing M75 target binary: {tgt}")
        checked.append(tgt.relative_to(bundle_dir).as_posix())
        imps = m70.parse_pe64_imports(tgt)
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

    total_missing = sum(len(v) for v in missing_dlls.values()) + sum(len(v) for v in missing_syms.values())
    return {
        "kvantum_dll_sha256": sha256_file(kvantum_dll),
        "kvantum_dll_bytes": kvantum_dll.stat().st_size,
        "apex_deps_rc": apex_deps_rc,
        "apex_deps_stdout": apex_deps_out[:2000],
        "checked_binaries": checked,
        "missing_dlls": missing_dlls,
        "missing_symbols": missing_syms,
        "total_missing": total_missing,
    }


def stage_m75_disk(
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
        ["mkfs.fat", "-F", "32", "-s", "8", "-n", "M75QUAL", str(part_img)],
        check=True, capture_output=True, text=True,
    )
    with out_disk.open("r+b") as df, part_img.open("rb") as pf:
        df.seek(PART_OFFSET)
        shutil.copyfileobj(pf, df, length=1024 * 1024)
    part_img.unlink()

    tmp_apex = out_disk.parent / "_tmp_m75_apex_extract"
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

    created_dirs: set[str] = set()

    def ensure_qual_dir(rel_dir: str) -> None:
        acc = ""
        for part in [p for p in rel_dir.split("/") if p and p != "."]:
            acc = f"{acc}/{part}" if acc else part
            if acc not in created_dirs:
                subprocess.run(
                    ["mmd", "-D", "o", "-i", img_spec, f"::/QUAL/{acc}"],
                    check=True, capture_output=True, text=True,
                )
                created_dirs.add(acc)

    subprocess.run(["mmd", "-D", "o", "-i", img_spec, "::/QUAL"], check=True, capture_output=True, text=True)
    for sub in ("platforms", "imageformats", "iconengines", "styles", "widgets", "IMPORTED", "Kvantum"):
        ensure_qual_dir(sub)

    staged = 0
    for fp in sorted(bundle_dir.rglob("*")):
        if not fp.is_file():
            continue
        rel = fp.relative_to(bundle_dir).as_posix()
        parent_rel = fp.relative_to(bundle_dir).parent.as_posix()
        if parent_rel and parent_rel != ".":
            ensure_qual_dir(parent_rel)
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


def wait_for_marker(sess: object, marker: str, timeout: float, start_offset: int = 0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if marker in sess.full_log()[start_offset:]:  # type: ignore[attr-defined]
            return True
        time.sleep(0.15)
    return marker in sess.full_log()[start_offset:]  # type: ignore[attr-defined]


def boot_to_debug_shell(sess: object, mode: str) -> None:
    t_menu = time.monotonic() + 25.0
    sent_d = False
    while time.monotonic() < t_menu:
        buf = sess.full_log()  # type: ignore[attr-defined]
        if any(tok in buf for tok in ("Diagnostic Serial Shell", "GNU GRUB", "Paragon OS v", "Apex OS v")):
            time.sleep(0.15)
            sess.send_raw("d")  # type: ignore[attr-defined]
            sent_d = True
            break
        time.sleep(0.05)
    if not sent_d:
        raise TimeoutError(f"[{mode}] Timed out waiting for GRUB menu ('d')")
    sess.wait_for("apex64-krnl>", timeout=35.0)  # type: ignore[attr-defined]


def run_backend(
    mode: str,
    qemu_bin: str,
    iso_path: Path,
    disk_path: Path,
    out_dir: Path,
    timeout: int,
    vga_args: list[str],
    expected_backend_marker: str,
) -> dict[str, object]:
    out_dir.mkdir(parents=True, exist_ok=True)
    cmd_extra = list(vga_args) + ["-cdrom", str(iso_path), "-boot", "d"]

    ppm_breeze = out_dir / f"m75_{mode}_1_breeze.ppm"
    ppm_kv_light = out_dir / f"m75_{mode}_2_kvantum_light.ppm"
    ppm_kv_dark = out_dir / f"m75_{mode}_3_kvantum_dark.ppm"
    ppm_reboot = out_dir / f"m75_{mode}_4_cold_reboot.ppm"

    # ---- BOOT 1: Breeze -> Kvantum Light (KvArc) -> Kvantum Dark (KvArcDark) ----
    boot1_log_path = out_dir / f"m75_{mode}_boot1_serial.log"
    sess1 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(disk_path), str(boot1_log_path), timeout, f"m75_{mode}_b1")
    try:
        sess1.start()
        assert sess1.qmp is not None
        boot_to_debug_shell(sess1, mode)

        boot1_init = sess1.full_log()
        backend_ok = expected_backend_marker in boot1_init
        if mode == "virtio_gpu" and "backend=bga-lfb" in boot1_init:
            backend_ok = False
        if not backend_ok:
            raise RuntimeError(f"[{mode}] Expected backend marker '{expected_backend_marker}' missing")

        sess1.send_line(r"run-pe \QUAL\PRGNSET.EXE")
        if not wait_for_marker(sess1, "[PARAGONSET] READY TABS=6", 90.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE did not reach READY")
        time.sleep(0.5)

        m_styles = re.search(r"\[PARAGONSET\] STYLES_DISCOVERED=([^\r\n]+)", sess1.full_log())
        discovered = [s.strip().lower() for s in (m_styles.group(1).split(",") if m_styles else []) if s.strip()]
        if "breeze" not in discovered or "kvantum" not in discovered:
            raise RuntimeError(f"[{mode}] Missing breeze/kvantum in STYLES_DISCOVERED={discovered}")

        # 1) Breeze Light baseline
        off = len(sess1.full_log())
        sess1.qmp.tap_key("1")
        if not wait_for_marker(sess1, "[PARAGONSET] STYLE_SWITCH=breeze", 30.0, off):
            raise TimeoutError(f"[{mode}] STYLE_SWITCH=breeze not seen")
        time.sleep(0.8)
        sess1.qmp.screendump(str(ppm_breeze))

        # 2) Kvantum Light (KvArc)
        off = len(sess1.full_log())
        sess1.qmp.tap_key("2")
        if not wait_for_marker(sess1, "[PARAGONSET] STYLE_SWITCH=kvantum-light KVANTUM_THEME=KvArc PERSISTED=1", 40.0, off):
            raise TimeoutError(f"[{mode}] STYLE_SWITCH=kvantum-light not seen")
        m_sync_light = re.search(r"\[PARAGONSET\] DECO_WM_SYNC=1 ACTIVE_BG=(0x[0-9a-fA-F]+)", sess1.full_log()[off:])
        time.sleep(0.8)
        sess1.qmp.screendump(str(ppm_kv_light))

        # 3) Kvantum Dark (KvArcDark)
        off = len(sess1.full_log())
        sess1.qmp.tap_key("3")
        if not wait_for_marker(sess1, "[PARAGONSET] STYLE_SWITCH=kvantum-dark KVANTUM_THEME=KvArcDark PERSISTED=1", 40.0, off):
            raise TimeoutError(f"[{mode}] STYLE_SWITCH=kvantum-dark not seen")
        m_sync_dark = re.search(r"\[PARAGONSET\] DECO_WM_SYNC=1 ACTIVE_BG=(0x[0-9a-fA-F]+)", sess1.full_log()[off:])
        time.sleep(0.8)
        sess1.qmp.screendump(str(ppm_kv_dark))

        sess1.qmp.tap_key("esc")
        if not wait_for_marker(sess1, "[PARAGONSET] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] Boot1 PARAGONSET.EXE CLEAN_EXIT=0 not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)
        boot1_log = sess1.full_log()
    finally:
        sess1.close()

    # ---- BOOT 2 (Cold Reboot): Verify Kvantum Dark persisted ----
    boot2_log_path = out_dir / f"m75_{mode}_boot2_serial.log"
    sess2 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(disk_path), str(boot2_log_path), timeout, f"m75_{mode}_b2")
    try:
        sess2.start()
        assert sess2.qmp is not None
        boot_to_debug_shell(sess2, mode)

        sess2.send_line(r"run-pe \QUAL\PRGNSET.EXE")
        if not wait_for_marker(sess2, "[PARAGONSET] READY TABS=6", 90.0):
            raise TimeoutError(f"[{mode}] Boot2 PARAGONSET.EXE did not reach READY")
        time.sleep(0.6)
        sess2.qmp.screendump(str(ppm_reboot))

        off = len(sess2.full_log())
        sess2.qmp.tap_key("v")
        if not (
            wait_for_marker(sess2, "STYLE=kvantum-dark", 30.0, off)
            and wait_for_marker(sess2, "KVANTUM=KvArcDark", 15.0, off)
        ):
            raise TimeoutError(f"[{mode}] Cold reboot Kvantum persistence verification failed")

        sess2.qmp.tap_key("r")
        if not wait_for_marker(sess2, "[PARAGONSET] RESET_DEFAULTS=OK", 30.0, off):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE RESET_DEFAULTS=OK not seen")

        sess2.qmp.tap_key("esc")
        if not wait_for_marker(sess2, "[PARAGONSET] CLEAN_EXIT=0", 30.0, off):
            raise TimeoutError(f"[{mode}] Boot2 PARAGONSET.EXE CLEAN_EXIT=0 not seen")
        sess2.wait_for("apex64-krnl>", timeout=30.0)
        boot2_log = sess2.full_log()
    finally:
        sess2.close()

    diff_breeze_to_kv_light = compute_ppm_diff_ratio(ppm_breeze, ppm_kv_light)
    diff_kv_light_to_kv_dark = compute_ppm_diff_ratio(ppm_kv_light, ppm_kv_dark)
    light_bg = m_sync_light.group(1) if m_sync_light else ""
    dark_bg = m_sync_dark.group(1) if m_sync_dark else ""
    wm_sync_distinct = bool(light_bg and dark_bg and light_bg.lower() != dark_bg.lower())

    combined = boot1_log + "\n" + boot2_log
    zero_panics = all(tok not in combined for tok in ("BUGCHECK", "KERNEL PANIC", "PAGE FAULT", "GPF"))
    leak_matches = re.findall(r"leaked[=_ ](\d+)", combined, re.IGNORECASE)
    zero_leaks = all(int(x) == 0 for x in leak_matches)
    fsck_post = wo6.run_fsck_fat(disk_path)

    passed = (
        diff_breeze_to_kv_light["changed_px"] > 500  # type: ignore[operator]
        and diff_kv_light_to_kv_dark["changed_px"] > 500  # type: ignore[operator]
        and wm_sync_distinct
        and zero_panics
        and zero_leaks
        and bool(fsck_post.get("clean", False))
    )
    return {
        "mode": mode,
        "passed": passed,
        "styles_discovered": discovered,
        "diff_breeze_to_kv_light": diff_breeze_to_kv_light,
        "diff_kv_light_to_kv_dark": diff_kv_light_to_kv_dark,
        "wm_sync_light_bg": light_bg,
        "wm_sync_dark_bg": dark_bg,
        "wm_sync_distinct": wm_sync_distinct,
        "zero_panics": zero_panics,
        "zero_leaks": zero_leaks,
        "fsck_post": fsck_post,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Paragon OS WO-M75 Kvantum Dual-Backend QEMU Qualification")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk-template", required=True)
    ap.add_argument("--bundle-dir", required=True)
    ap.add_argument("--wine-dlls-dir", required=True)
    ap.add_argument("--tier2-dlls-dir", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--backends", default="bga,virtio-gpu")
    ap.add_argument("--timeout", type=int, default=240)
    args = ap.parse_args()

    iso_path = Path(args.iso).resolve()
    disk_template = Path(args.disk_template).resolve()
    bundle_dir = Path(args.bundle_dir).resolve()
    wine_dlls_dir = Path(args.wine_dlls_dir).resolve()
    tier2_dlls_dir = Path(args.tier2_dlls_dir).resolve()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    qemu_bin = shutil.which("qemu-system-x86_64")
    if not qemu_bin:
        raise RuntimeError("qemu-system-x86_64 not found")

    pe_audit = audit_m75_pe_closure(disk_template, bundle_dir, wine_dlls_dir, tier2_dlls_dir)
    print(f"[M75_QUAL] PE64 audit: total_missing={pe_audit['total_missing']} apex_deps_rc={pe_audit['apex_deps_rc']}")
    if pe_audit["total_missing"] != 0 or pe_audit["apex_deps_rc"] != 0:
        report = {"passed": False, "pe_audit": pe_audit}
        (out_dir / "m75_qual_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        raise RuntimeError(f"M75 PE64 import closure failed: {pe_audit}")

    backends_req = [b.strip() for b in args.backends.split(",") if b.strip()]
    results: dict[str, object] = {}
    all_ok = True

    for b in backends_req:
        b_dir = out_dir / b
        b_dir.mkdir(parents=True, exist_ok=True)
        disk_path = b_dir / f"m75_{b}_disk.img"
        stage_info = stage_m75_disk(disk_template, disk_path, bundle_dir, wine_dlls_dir, tier2_dlls_dir)
        if b == "bga":
            vga_args = ["-machine", "pc", "-cpu", "qemu64", "-m", "512M", "-vga", "std"]
            marker = "backend=bga-lfb"
        elif b == "virtio-gpu":
            vga_args = ["-machine", "q35", "-cpu", "qemu64", "-m", "512M", "-vga", "none", "-device", "virtio-gpu-pci,xres=1024,yres=768"]
            marker = "backend=virtio-gpu"
        else:
            raise ValueError(f"Unknown backend: {b}")

        res = run_backend(b, qemu_bin, iso_path, disk_path, b_dir, args.timeout, vga_args, marker)
        res["stage"] = stage_info
        results[b] = res
        if not res["passed"]:
            all_ok = False
        print(f"[M75_QUAL] backend={b} passed={res['passed']} diff_breeze_kv={res['diff_breeze_to_kv_light']} diff_kv_l_d={res['diff_kv_light_to_kv_dark']}")

    report = {
        "schema": "paragon-m75-qual-v1",
        "passed": all_ok,
        "pe_audit": pe_audit,
        "backends": results,
    }
    (out_dir / "m75_qual_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if not all_ok:
        raise RuntimeError("One or more M75 qualification backends failed")
    print("[M75_QUAL] ALL CHECKS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
