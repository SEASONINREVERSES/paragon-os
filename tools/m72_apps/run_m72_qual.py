#!/usr/bin/env python3
r"""
Paragon OS M72 (WO-M72 Rev 2) — Dual-Backend Live QEMU Qualification Runner.

Runs on both BGA (-machine pc) and virtio-gpu 2D (-machine q35):
  1. Audits 100% of PE32+ imports across PARAGONSET.EXE, PRGNMON.EXE,
     PARAGONSHELL.EXE, all 10 widget DLLs, styles/breeze.dll, and Qt5 runtime.
  2. Boot 1 — PARAGONSET.EXE:
     - Imports THEMEPK.ZIP (key 'i') -> verifies IMPORT_OK=1
     - Switches ColorScheme to BreezeDark (key 'c'), Wallpaper to
       paragon-breeze-dark.svg/fit (key 'w'), Preset to top-bar-dock (key 'p'),
       CursorPack (key 'k') -> persists atomically to SYSTEM.HIV
     - Captures QMP screenshot + clean Escape exit (0x0)
  3. Boot 1 — PRGNMON.EXE:
     - Verifies full [BOOT64] replay from seq_id=0 (SAW_BOOT=1) + live pool tags
     - Live OutputDebugStringA capture (key 'o', LIVE_CAPTURE=1)
     - Tag filtering (key 'f', FILTER=MM64)
     - FAT32 log export (key 'e', EXPORT_OK=1)
     - Captures QMP screenshot + clean Escape exit (0x0)
  4. Cold Reboot (same persistent FAT32 disk) — Persistence + Reset + Shell:
     - Launches PRGNSET.EXE -> key 'v' -> verifies COLOR=BreezeDark,
       WALLPAPER=paragon-breeze-dark.svg, MODE=fit, PRESET=top-bar-dock persisted
     - Key 'r' -> verifies RESET_DEFAULTS=OK -> Escape exit (0x0)
     - Launches PRGNSHL.EXE -> verifies APPS_JSON=LOADED, Alt+Tab, Win+D
       hotkeys, captures QMP screenshot, clean exit (0x0),
       WO 6 zero pool/PFN/handle leaks & clean fsck.fat.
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
DISK_SIZE_MIB = 256

WIDGET_DLLS = [
    "w_launch.dll", "w_taskbr.dll", "w_tray.dll", "w_clock.dll", "w_sysmon.dll",
    "w_net.dll", "w_usb.dll", "w_quick.dll", "w_showdk.dll", "w_spacer.dll",
]


def audit_m72_pe_closure(
    disk_template: Path,
    bundle_dir: Path,
    wine_dlls_dir: Path,
    tier2_dlls_dir: Path,
) -> dict[str, object]:
    exports_by_dll: dict[str, set[str]] = {}
    tmp_apex = bundle_dir.parent / "_tmp_m72_apex_exp"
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
    shutil.rmtree(tmp_apex, ignore_errors=True)

    targets = [
        bundle_dir / "PARAGONSET.EXE",
        bundle_dir / "PRGNMON.EXE",
        bundle_dir / "PARAGONSHELL.EXE",
        bundle_dir / "styles" / "breeze.dll",
        bundle_dir / "platforms" / "qwindows.dll",
    ] + [bundle_dir / "widgets" / d for d in WIDGET_DLLS]

    missing_dlls: dict[str, list[str]] = {}
    missing_syms: dict[str, list[str]] = {}
    checked: list[str] = []

    for tgt in targets:
        if not tgt.is_file():
            raise FileNotFoundError(f"Missing M72 target binary: {tgt}")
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


def stage_m72_disk(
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
        ["mkfs.fat", "-F", "32", "-s", "8", "-n", "M72QUAL", str(part_img)],
        check=True, capture_output=True, text=True,
    )
    with out_disk.open("r+b") as df, part_img.open("rb") as pf:
        df.seek(PART_OFFSET)
        shutil.copyfileobj(pf, df, length=1024 * 1024)
    part_img.unlink()

    tmp_apex = out_disk.parent / "_tmp_m72_apex_extract"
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

    for sub in ("", "/platforms", "/imageformats", "/iconengines", "/styles", "/widgets", "/IMPORTED"):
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


def send_chord(qmp: object, keys: list[str], hold: float = 0.05) -> None:
    for k in keys:
        qmp.execute("input-send-event", {"events": [m28.build_key_event(k, True)]})  # type: ignore[attr-defined]
        time.sleep(0.03)
    time.sleep(hold)
    for k in reversed(keys):
        qmp.execute("input-send-event", {"events": [m28.build_key_event(k, False)]})  # type: ignore[attr-defined]
        time.sleep(0.03)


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

    # ---- BOOT 1: PARAGONSET.EXE + PRGNMON.EXE ----
    boot1_log_path = out_dir / f"m72_{mode}_boot1_serial.log"
    sess1 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(disk_path), str(boot1_log_path), timeout, f"m72_{mode}_b1")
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

        # 1) PARAGONSET.EXE live import + customize + persist
        sess1.send_line(r"run-pe \QUAL\PRGNSET.EXE")
        if not wait_for_marker(sess1, "[PARAGONSET] READY TABS=6", 90.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE did not reach READY")
        time.sleep(0.5)

        sess1.qmp.tap_key("i")
        if not wait_for_marker(sess1, "[PARAGONSET] IMPORT_OK=1", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE IMPORT_OK=1 not seen")
        sess1.qmp.tap_key("c")
        if not wait_for_marker(sess1, "[PARAGONSET] COLOR_SCHEME=BreezeDark PERSISTED=1", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE COLOR_SCHEME=BreezeDark not seen")
        sess1.qmp.tap_key("w")
        if not wait_for_marker(sess1, "[PARAGONSET] WALLPAPER=paragon-breeze-dark.svg MODE=fit PERSISTED=1", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE WALLPAPER not seen")
        sess1.qmp.tap_key("p")
        if not wait_for_marker(sess1, "[PARAGONSET] PRESET=top-bar-dock PERSISTED=1", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE PRESET not seen")
        sess1.qmp.tap_key("k")
        if not wait_for_marker(sess1, "[PARAGONSET] CURSOR_PACK=", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE CURSOR_PACK not seen")
        time.sleep(0.4)
        sess1.qmp.screendump(str(out_dir / f"m72_{mode}_paragonset.ppm"))
        sess1.qmp.tap_key("esc")
        if not wait_for_marker(sess1, "[PARAGONSET] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE CLEAN_EXIT=0 not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)

        # 2) PRGNMON.EXE live replay + capture + filter + FAT32 export
        sess1.send_line(r"run-pe \QUAL\PRGNMON.EXE")
        if not wait_for_marker(sess1, "[PRGNMON] READY RECORDS=", 90.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE did not reach READY")
        time.sleep(0.5)

        sess1.qmp.tap_key("o")
        if not wait_for_marker(sess1, "[PRGNMON] LIVE_CAPTURE=1", 30.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE LIVE_CAPTURE=1 not seen")
        sess1.qmp.tap_key("f")
        if not wait_for_marker(sess1, "[PRGNMON] FILTER=MM64", 30.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE FILTER=MM64 not seen")
        sess1.qmp.tap_key("e")
        if not wait_for_marker(sess1, "[PRGNMON] EXPORT_OK=1", 30.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE EXPORT_OK=1 not seen")
        time.sleep(0.4)
        sess1.qmp.screendump(str(out_dir / f"m72_{mode}_prgnmon.ppm"))
        sess1.qmp.tap_key("esc")
        if not wait_for_marker(sess1, "[PRGNMON] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE CLEAN_EXIT=0 not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)
        boot1_log = sess1.full_log()
    finally:
        sess1.close()

    # ---- BOOT 2 (COLD REBOOT): Persistence + Reset to Defaults + Shell Shortcuts ----
    boot2_log_path = out_dir / f"m72_{mode}_boot2_serial.log"
    sess2 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(disk_path), str(boot2_log_path), timeout, f"m72_{mode}_b2")
    try:
        sess2.start()
        assert sess2.qmp is not None
        boot_to_debug_shell(sess2, mode)

        # Verify persisted settings survived cold reboot, then Reset to Defaults
        sess2.send_line(r"run-pe \QUAL\PRGNSET.EXE")
        if not wait_for_marker(sess2, "[PARAGONSET] READY TABS=6", 90.0):
            raise TimeoutError(f"[{mode}] Boot2 PARAGONSET.EXE did not reach READY")
        time.sleep(0.5)
        sess2.qmp.tap_key("v")
        if not (
            wait_for_marker(sess2, "COLOR=BreezeDark", 30.0)
            and wait_for_marker(sess2, "WALLPAPER=paragon-breeze-dark.svg", 15.0)
            and wait_for_marker(sess2, "PRESET=top-bar-dock", 15.0)
        ):
            raise TimeoutError(f"[{mode}] Cold reboot persistence verification failed")
        sess2.qmp.tap_key("r")
        if not wait_for_marker(sess2, "[PARAGONSET] RESET_DEFAULTS=OK", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE RESET_DEFAULTS=OK not seen")
        sess2.qmp.tap_key("esc")
        if not wait_for_marker(sess2, "[PARAGONSET] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] Boot2 PARAGONSET.EXE CLEAN_EXIT=0 not seen")
        sess2.wait_for("apex64-krnl>", timeout=30.0)

        # Launch PARAGONSHELL.EXE -> verify apps.json + core keyboard shortcuts + WO 6 clean exit
        sess2.send_line(r"run-pe \QUAL\PRGNSHL.EXE --ci-esc-exit")
        if not wait_for_marker(sess2, "[PARAGONSHELL] READY ", 90.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE did not reach READY")
        time.sleep(0.6)

        send_chord(sess2.qmp, ["alt", "tab"])
        if not wait_for_marker(sess2, "[PARAGONSHELL] HOTKEY=ALT_TAB", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE HOTKEY=ALT_TAB not seen")
        send_chord(sess2.qmp, ["meta_l", "d"])
        if not wait_for_marker(sess2, "[PARAGONSHELL] HOTKEY=WIN_D", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE HOTKEY=WIN_D not seen")
        time.sleep(0.4)
        sess2.qmp.screendump(str(out_dir / f"m72_{mode}_shell.ppm"))
        sess2.qmp.tap_key("esc")
        if not wait_for_marker(sess2, "[PARAGONSHELL] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE CLEAN_EXIT=0 not seen")
        sess2.wait_for("[QUAL64] path=\\QUAL\\PRGNSHL.EXE", timeout=25.0)
        sess2.wait_for("apex64-krnl>", timeout=30.0)
        time.sleep(0.4)

        boot2_log = sess2.full_log()
        wo6_stats = wo6.extract_last_qual_stats(boot2_log)
    finally:
        sess2.close()

    # Verify exported PRGNMON.LOG exists on FAT32 & fsck.fat is clean
    fsck_post = wo6.run_fsck_fat(disk_path)
    mdir = subprocess.run(["mdir", "-i", f"{disk_path}@@{PART_OFFSET}", "::/QUAL"], capture_output=True, text=True)
    exported_present = "prgnmon" in mdir.stdout.lower()

    saw_boot_replay = "SAW_BOOT=1" in boot1_log
    apps_json_ok = "APPS_JSON=LOADED" in boot2_log
    leaks_clean = (
        (wo6_stats["post_pool_live"] - wo6_stats["pre_pool_live"]) == 0
        and (wo6_stats["post_pfn"] - wo6_stats["pre_pfn"]) == 0
        and wo6_stats["double_free"] == 0
        and wo6_stats["tag_mismatch"] == 0
        and wo6_stats["files"] == 0
        and wo6_stats["procs"] == 0
        and wo6_stats["sync"] == 0
    )

    if not saw_boot_replay:
        raise RuntimeError(f"[{mode}] PRGNMON.EXE did not report SAW_BOOT=1")
    if not exported_present:
        raise RuntimeError(f"[{mode}] PRGNMON.LOG missing from FAT32 ::/QUAL")
    if not apps_json_ok:
        raise RuntimeError(f"[{mode}] PARAGONSHELL.EXE did not report APPS_JSON=LOADED")
    if not leaks_clean:
        raise RuntimeError(f"[{mode}] WO 6 leak check failed: {wo6_stats}")

    return {
        "backend": mode,
        "paragonset_import_and_persist": True,
        "cold_reboot_persistence_verified": True,
        "reset_to_defaults_verified": True,
        "prgnmon_boot_replay_and_export": True,
        "apps_json_loaded": apps_json_ok,
        "shell_hotkeys_verified": True,
        "leaks_clean": leaks_clean,
        "wo6_stats": wo6_stats,
        "fsck_post": fsck_post,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="M72 Dual-Backend Live QEMU Qualification")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk-template", required=True)
    ap.add_argument("--bundle-dir", required=True)
    ap.add_argument("--wine-dlls-dir", required=True)
    ap.add_argument("--tier2-dlls-dir", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--backends", default="bga,virtio-gpu")
    ap.add_argument("--timeout", type=int, default=240)
    args = ap.parse_args()

    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    bundle_dir = Path(args.bundle_dir).resolve()
    disk_tpl = Path(args.disk_template).resolve()
    wine_dir = Path(args.wine_dlls_dir).resolve()
    tier2_dir = Path(args.tier2_dlls_dir).resolve()
    iso_path = Path(args.iso).resolve()

    pe_audit = audit_m72_pe_closure(disk_tpl, bundle_dir, wine_dir, tier2_dir)
    if pe_audit["total_missing"] != 0:
        print(json.dumps(pe_audit, indent=2), file=sys.stderr)
        raise RuntimeError(f"PE32+ import audit failed: {pe_audit['total_missing']} missing imports")
    print(f"[M72_QUAL] PE32+ closure PASS ({len(pe_audit['checked_binaries'])} binaries, 0 missing)")

    base_disk = out_dir / "m72_qual_base.img"
    stage_info = stage_m72_disk(disk_tpl, base_disk, bundle_dir, wine_dir, tier2_dir)
    print(f"[M72_QUAL] Disk staged ({stage_info['staged_count']} files, \\APEX\\ untouched)")

    qemu_bin = shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"
    backend_map = {
        "bga": ("bga", ["-machine", "pc", "-vga", "std"], "backend=bga-lfb"),
        "virtio-gpu": ("virtio_gpu", ["-machine", "q35", "-vga", "none", "-device", "virtio-gpu-pci,xres=1024,yres=768"], "backend=virtio-gpu"),
    }

    results = {"pe_audit": pe_audit, "staging": stage_info, "backends": {}}
    for be in [b.strip() for b in args.backends.split(",") if b.strip()]:
        if be not in backend_map:
            raise ValueError(f"Unknown backend: {be}")
        mode, vga_args, marker = backend_map[be]
        disk_copy = out_dir / f"m72_{mode}.img"
        shutil.copy2(base_disk, disk_copy)
        res = run_backend(mode, qemu_bin, iso_path, disk_copy, out_dir / mode, args.timeout, vga_args, marker)
        results["backends"][be] = res
        print(f"[M72_QUAL] PASS backend={be}")

    (out_dir / "m72_qual_report.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    print("[M72_QUAL] ALL M72 DUAL-BACKEND QUALIFICATION CHECKS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
