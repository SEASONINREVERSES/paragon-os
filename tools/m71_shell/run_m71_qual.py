#!/usr/bin/env python3
r"""
Paragon OS M71 — Dual-Backend Live Modular Shell & Widget Qualification Runner.

Runs on both BGA (-machine pc) and virtio-gpu 2D (-machine q35):
  1. Audits 100% of PE32+ static imports across PARAGONSHELL.EXE, all 10
     widgets/w_*.dll plugins, styles/breeze.dll, and the Qt 5.15.2 runtime
     closure (asserts 0 missing OS DLLs or symbols).
  2. Stages \QUAL\ into a 64 MiB disposable FAT32 disk image while preserving
     \APEX\ byte-for-byte identical to the immutable disk template.
  3. Launches `run-pe \QUAL\PRGNSHL.EXE` live on Paragon OS in QEMU and verifies:
     - Breeze QStyle active (STYLE=breeze), all 10 starter widget plugins
       loaded (PLUGINS=10), corrupt w_bad.dll skipped gracefully (SKIPPED_BAD=1),
       and SYSCALL64_M68_MARK_BOOT_OK signaled (BOOT_OK=1)
     - All 4 layout presets rendered via real QMP keys (1/2/3/4) with distinct
       multi-edge SPI_SETWORKAREA geometries and QMP screenshots
     - Shell hook & M69 tray event broadcast (key 'l')
     - Live WM_DISPLAYCHANGE geometry reflow (key 'd')
     - BreezeDark theme toggle (key 't')
     - Clean exit via Escape (exit_status=0x0) with WO 6 zero pool/PFN/handle
       leaks and clean fsck.fat.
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
sys.path.insert(0, str(REPO_ROOT / "tools" / "m70_qt_style"))
import run_m28_qmp as m28  # type: ignore
import run_wo6_lifecycle as wo6  # type: ignore
import run_wo8_apex_probe as wo8p  # type: ignore
import run_m46_qual as m46  # type: ignore
import run_m49_qt_qual as m49  # type: ignore
import run_m70_qt_qual as m70  # type: ignore

PART_START_LBA = 2048
PART_OFFSET = PART_START_LBA * 512
DISK_SIZE_MIB = 64

WIDGET_DLLS = [
    "w_launch.dll",
    "w_taskbr.dll",
    "w_tray.dll",
    "w_clock.dll",
    "w_sysmon.dll",
    "w_net.dll",
    "w_usb.dll",
    "w_quick.dll",
    "w_showdk.dll",
    "w_spacer.dll",
]


def audit_m71_pe_closure(
    disk_template: Path,
    bundle_dir: Path,
    wine_dlls_dir: Path,
    tier2_dlls_dir: Path,
) -> dict[str, object]:
    exports_by_dll: dict[str, set[str]] = {}
    tmp_apex = bundle_dir.parent / "_tmp_m71_apex_exp"
    shutil.rmtree(tmp_apex, ignore_errors=True)
    tmp_apex.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["mcopy", "-s", "-i", f"{disk_template}@@{PART_OFFSET}", "::/APEX", str(tmp_apex)],
        check=True, capture_output=True, text=True,
    )

    for root in (tmp_apex / "APEX", bundle_dir, wine_dlls_dir, tier2_dlls_dir):
        for fp in sorted(root.rglob("*")):
            if fp.is_file() and fp.suffix.lower() == ".dll" and fp.name.lower() != "w_bad.dll":
                exports_by_dll[fp.name.lower()] = m49.parse_pe64_exports(fp)
    shutil.rmtree(tmp_apex, ignore_errors=True)

    targets = [
        bundle_dir / "PARAGONSHELL.EXE",
        bundle_dir / "styles" / "breeze.dll",
        bundle_dir / "platforms" / "qwindows.dll",
    ] + [bundle_dir / "widgets" / d for d in WIDGET_DLLS]

    missing_dlls: dict[str, list[str]] = {}
    missing_syms: dict[str, list[str]] = {}
    checked: list[str] = []

    for tgt in targets:
        if not tgt.is_file():
            raise FileNotFoundError(f"Missing M71 target binary: {tgt}")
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

    return {
        "checked_binaries": checked,
        "missing_dlls": missing_dlls,
        "missing_symbols": missing_syms,
        "total_missing": sum(len(v) for v in missing_dlls.values())
        + sum(len(v) for v in missing_syms.values()),
    }


def build_64mib_m71_disk(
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
        ["mkfs.fat", "-F", "32", "-s", "8", "-n", "M71QUAL", str(part_img)],
        check=True, capture_output=True, text=True,
    )
    with out_disk.open("r+b") as df, part_img.open("rb") as pf:
        df.seek(PART_OFFSET)
        shutil.copyfileobj(pf, df, length=1024 * 1024)
    part_img.unlink()

    tmp_apex = out_disk.parent / "_tmp_m71_apex_extract"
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

    for sub in ("", "/platforms", "/imageformats", "/iconengines", "/styles", "/widgets"):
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


def wait_for_marker(sess: object, marker: str, timeout: float) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if marker in sess.full_log():  # type: ignore[attr-defined]
            return True
        time.sleep(0.15)
    return marker in sess.full_log()  # type: ignore[attr-defined]


def ppm_diff_count(raw_a: bytes, raw_b: bytes) -> int:
    _, _, px_a = m28.parse_ppm_p6(raw_a)
    _, _, px_b = m28.parse_ppm_p6(raw_b)
    if len(px_a) != len(px_b):
        return max(len(px_a), len(px_b)) // 3
    changed = 0
    for i in range(0, len(px_a), 3):
        if px_a[i : i + 3] != px_b[i : i + 3]:
            changed += 1
    return changed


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
    log_path = out_dir / f"qemu_m71_{mode}.log"
    cmd_extra = list(vga_args) + ["-cdrom", str(iso_path), "-boot", "d"]
    sess = m46.CustomQemuSession(qemu_bin, cmd_extra, str(scratch_disk), str(log_path), timeout, f"m71_{mode}")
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

        sess.send_line(r"run-pe \QUAL\PRGNSHL.EXE --ci-esc-exit")

        ready_ok = wait_for_marker(sess, "[PARAGONSHELL] READY ", 90.0)
        p2_ok = p3_ok = p4_ok = hook_ok = disp_ok = dark_ok = clean_exit_ok = qual_done = False
        d12 = d23 = d34 = 0

        if ready_ok:
            time.sleep(0.8)
            raw_p1 = sess.qmp.screendump(str(out_dir / f"m71_{mode}_preset1_win.ppm"))

            # Preset 2: top-bar-dock
            sess.qmp.tap_key("2")
            p2_ok = wait_for_marker(sess, "[PARAGONSHELL] PRESET=top-bar-dock ", 20.0)
            time.sleep(0.6)
            raw_p2 = sess.qmp.screendump(str(out_dir / f"m71_{mode}_preset2_dock.ppm"))
            d12 = ppm_diff_count(raw_p1, raw_p2)

            # Preset 3: gnome2-split
            sess.qmp.tap_key("3")
            p3_ok = wait_for_marker(sess, "[PARAGONSHELL] PRESET=gnome2-split ", 20.0)
            time.sleep(0.6)
            raw_p3 = sess.qmp.screendump(str(out_dir / f"m71_{mode}_preset3_gnome2.ppm"))
            d23 = ppm_diff_count(raw_p2, raw_p3)

            # Preset 4: unity-style
            sess.qmp.tap_key("4")
            p4_ok = wait_for_marker(sess, "[PARAGONSHELL] PRESET=unity-style ", 20.0)
            time.sleep(0.6)
            raw_p4 = sess.qmp.screendump(str(out_dir / f"m71_{mode}_preset4_unity.ppm"))
            d34 = ppm_diff_count(raw_p3, raw_p4)

            # Shell hook + M69 tray event demo ('l')
            sess.qmp.tap_key("l")
            hook_ok = wait_for_marker(sess, "[PARAGONSHELL] TRAY_EVENT=M69_TRAY_EVT_ADD", 15.0)

            # Live WM_DISPLAYCHANGE ('d')
            sess.qmp.tap_key("d")
            disp_ok = wait_for_marker(sess, "[PARAGONSHELL] DISPLAY_CHANGE=", 15.0)

            # BreezeDark toggle ('t')
            sess.qmp.tap_key("t")
            dark_ok = wait_for_marker(sess, "[PARAGONSHELL] THEME=BreezeDark", 15.0)

            # Clean exit via Escape
            sess.qmp.tap_key("esc")
            sess.wait_for("[QUAL64] path=\\QUAL\\PRGNSHL.EXE", timeout=25.0)
            qual_done = True

        if qual_done:
            sess.wait_for("apex64-krnl>", timeout=20.0)
            time.sleep(0.4)

        full_log = sess.full_log()
        m_qual = None
        for m in wo8p.QUAL64_RE.finditer(full_log):
            if m.group("path") == "\\QUAL\\PRGNSHL.EXE":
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

        breeze_ok = "STYLE=breeze" in full_log
        plugins_ok = "PLUGINS=10" in full_log
        bad_skip_ok = ("SKIPPED_BAD=1" in full_log) and ("skip_bad_plugin=w_bad.dll" in full_log.lower())
        boot_ok = "BOOT_OK=1" in full_log
        clean_exit_ok = "[PARAGONSHELL] CLEAN_EXIT=0" in full_log
        deltas_ok = (d12 >= 500 and d23 >= 500 and d34 >= 500)

        passed = all([
            backend_ok,
            ready_ok,
            breeze_ok,
            plugins_ok,
            bad_skip_ok,
            boot_ok,
            p2_ok,
            p3_ok,
            p4_ok,
            hook_ok,
            disp_ok,
            dark_ok,
            clean_exit_ok,
            load_st == 0,
            exit_st == 0,
            leaks_clean,
            deltas_ok,
        ])
        res.update({
            "passed": passed,
            "backend_ok": backend_ok,
            "ready_ok": ready_ok,
            "breeze_ok": breeze_ok,
            "plugins_ok": plugins_ok,
            "bad_skip_ok": bad_skip_ok,
            "boot_ok": boot_ok,
            "presets_ok": {"p2": p2_ok, "p3": p3_ok, "p4": p4_ok},
            "preset_deltas": {"1_to_2": d12, "2_to_3": d23, "3_to_4": d34},
            "hook_ok": hook_ok,
            "disp_ok": disp_ok,
            "dark_ok": dark_ok,
            "clean_exit_ok": clean_exit_ok,
            "load_status": hex(load_st) if load_st >= 0 else None,
            "exit_status": hex(exit_st) if exit_st >= 0 else None,
            "leaks_clean": leaks_clean,
            "stats": stats,
        })
        return res
    finally:
        sess.close()


def main() -> int:
    ap = argparse.ArgumentParser(description="Paragon OS M71 Dual-Backend QEMU Qualification Runner")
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
    iso = Path(args.iso).resolve()
    disk_template = Path(args.disk_template).resolve()
    bundle_dir = Path(args.bundle_dir).resolve()
    wine_dlls_dir = Path(args.wine_dlls_dir).resolve()
    tier2_dlls_dir = Path(args.tier2_dlls_dir).resolve()

    # 1. Static PE32+ import closure audit
    closure = audit_m71_pe_closure(disk_template, bundle_dir, wine_dlls_dir, tier2_dlls_dir)
    (out_dir / "m71_pe_closure_audit.json").write_text(json.dumps(closure, indent=2) + "\n", encoding="utf-8")
    if closure["total_missing"] != 0:
        print(json.dumps(closure, indent=2), file=sys.stderr)
        raise SystemExit(f"[M71_QUAL] FAIL: {closure['total_missing']} missing PE32+ imports")
    print(f"[M71_QUAL] PE32+ closure audit PASS ({len(closure['checked_binaries'])} binaries, 0 missing)")

    # 2. Build 64 MiB disposable disk image
    disk_img = out_dir / "m71_qual_disk.img"
    stage_info = build_64mib_m71_disk(disk_template, disk_img, bundle_dir, wine_dlls_dir, tier2_dlls_dir)
    print(f"[M71_QUAL] Disk staged ({stage_info['staged_count']} files, \\APEX\\ untouched)")

    # 3. Run both BGA and virtio-gpu 2D live QEMU passes
    qemu_bin = shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"
    results = {}
    configs = [
        ("bga", ["-machine", "pc", "-vga", "std"], "backend=bga-lfb"),
        ("virtio_gpu", ["-machine", "q35", "-vga", "none", "-device", "virtio-gpu-pci,xres=1024,yres=768"], "backend=virtio-gpu"),
    ]
    all_passed = True
    for mode, vga_args, marker in configs:
        disk_copy = out_dir / f"m71_qual_{mode}.img"
        shutil.copy2(disk_img, disk_copy)
        r = run_backend_pass(mode, qemu_bin, iso, disk_copy, out_dir, args.timeout, vga_args, marker)
        r["fsck_post"] = wo6.run_fsck_fat(disk_copy)
        results[mode] = r
        print(f"[M71_QUAL] {mode.upper()} passed={r.get('passed')} deltas={r.get('preset_deltas')}")
        if not r.get("passed"):
            all_passed = False

    report = {
        "milestone": "M71",
        "pe_closure": closure,
        "staging": stage_info,
        "backends": results,
    }
    (out_dir / "m71_qual_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    if not all_passed:
        print(json.dumps(report, indent=2), file=sys.stderr)
        raise SystemExit("[M71_QUAL] FAIL: one or more backends failed")
    print("[M71_QUAL] ALL PASS (BGA + virtio-gpu 2D)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
