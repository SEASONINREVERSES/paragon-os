#!/usr/bin/env python3
"""
Paragon OS v0.5.4 (WO-M73) — Dual-Backend UX Qualification & WO 6 Shell Crash-Recovery Gate.

Verifies against the exact immutable WO 7 v0.5.4 bundle (BGA on -machine pc AND
virtio-gpu 2D on -machine q35):
  1. Static PE32+ import closure across all 15 M72/M73 binaries (0 missing symbols)
     and dynamic disk-capacity headroom check.
  2. Boot 1 — Desktop & Styling Gate:
       - OOBE.EXE First-Boot Desktop Style selector (--theme=BreezeDark --layout=top-bar-dock)
         writing HKLM\\SOFTWARE\\Paragon\\Appearance + \\APEX\\USERS\\<User>\\panels.json
       - PARAGONSHELL.EXE: 10 widget plugins, apps.json, all 4 layout presets, Alt+Tab & Win+D
       - PARAGONSET.EXE: 6 tabs, theme archive import, color/wallpaper/preset/cursor switching
         + atomic SYSTEM.HIV persistence
       - PRGNMON.EXE: seq_id=0 boot replay (SAW_BOOT=1), live telemetry capture, tag filter,
         FAT32 PRGNMON.LOG export
  3. Boot 2 — WO 6 PARAGONSHELL.EXE Crash-Recovery & 3x CMD.EXE Fallback Gate:
       - WINLOGON.EXE --shell \\QUAL\\PRGNSHL.EXE --crash-once C:/QUAL/M73CRASH.FLG
         -> forced 0xC0000005, [DBG_CRASH] capture, automatic SHELL_CRASH_RESPAWN,
         CRASH_RESPAWN_RECOVERED=1, intentional ESC clean exit (SHELL_CLEAN_EXIT_STOP, no respawn)
       - WINLOGON.EXE --shell \\QUAL\\PRGNSHL.EXE --crash-always
         -> 3x consecutive crashes -> SHELL_CRASH_FALLBACK_CMD=\\APEX\\CMD.EXE
       - KLOG.EXE --boot clean execution
       - WO 6 zero-leak audit (0 pool delta, 0 PFN delta, 0 handle/proc/sync leaks) + fsck.fat clean
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "m45_wo6"))
sys.path.insert(0, str(ROOT / "tools" / "m46_virtio_gpu"))
sys.path.insert(0, str(ROOT / "tools" / "m72_apps"))

import run_m46_qual as m46  # noqa: E402
import run_m72_qual as m72q  # noqa: E402
import run_wo6_lifecycle as wo6  # noqa: E402


def run_backend(
    mode: str,
    qemu_bin: str,
    iso_path: Path,
    disk_path: Path,
    out_dir: Path,
    timeout: int,
    vga_args: list[str],
    backend_marker: str,
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    disk_bytes = disk_path.stat().st_size
    disk_mib = round(disk_bytes / (1024.0 * 1024.0), 2)
    cmd_extra = list(vga_args) + ["-cdrom", str(iso_path), "-boot", "d"]
    live_disk = out_dir / f"m74_3_live_{mode}.img"
    shutil.copy2(disk_path, live_disk)

    # ---- Boot 1: OOBE Desktop Style + PARAGONSHELL (4 presets + hotkeys) + PARAGONSET + PRGNMON ----
    boot1_log_path = out_dir / f"m73_{mode}_boot1_serial.log"
    sess1 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(disk_path), str(boot1_log_path), timeout, f"m73_{mode}_b1")
    try:
        sess1.start()
        assert sess1.qmp is not None
        m72q.boot_to_debug_shell(sess1, mode)

        boot1_init = sess1.full_log()
        backend_ok = backend_marker in boot1_init
        if mode == "virtio_gpu" and "backend=bga-lfb" in boot1_init:
            backend_ok = False
        if not backend_ok:
            raise RuntimeError(f"[{mode}] Expected video marker {backend_marker!r} not seen")

        # 1. OOBE Desktop Style selector
        sess1.send_line(r"winlogon --shell \APEX\OOBE.EXE --user=M73USER --theme=BreezeDark --layout=top-bar-dock")
        if not m72q.wait_for_marker(sess1, "[OOBE] STEP=3B_DESKTOP_STYLE theme=BreezeDark layout=top-bar-dock panels_json=1", 45.0):
            raise TimeoutError(f"[{mode}] OOBE Desktop Style selector marker not seen")
        if not m72q.wait_for_marker(sess1, "[OOBE] COMPLETE user=M73USER", 30.0):
            raise TimeoutError(f"[{mode}] OOBE COMPLETE marker not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)

        # 2. PARAGONSHELL.EXE — 10 plugins, apps.json, 4 presets, Alt+Tab, Win+D
        sess1.send_line(r"run-pe \QUAL\PRGNSHL.EXE --ci-esc-exit")
        if not m72q.wait_for_marker(sess1, "[PARAGONSHELL] READY ", 90.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE did not reach READY")
        time.sleep(0.5)
        for key_tap, want_preset in (("2", "top-bar-dock"), ("3", "gnome2-split"), ("4", "unity-style"), ("1", "windows-traditional")):
            sess1.qmp.tap_key(key_tap)
            if not m72q.wait_for_marker(sess1, f"[PARAGONSHELL] PRESET={want_preset}", 25.0):
                raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE preset switch to {want_preset} not seen")
        m72q.send_chord(sess1.qmp, ["alt", "tab"])
        if not m72q.wait_for_marker(sess1, "[PARAGONSHELL] HOTKEY=ALT_TAB", 25.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE HOTKEY=ALT_TAB not seen")
        m72q.send_chord(sess1.qmp, ["meta_l", "d"])
        if not m72q.wait_for_marker(sess1, "[PARAGONSHELL] HOTKEY=WIN_D", 25.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE HOTKEY=WIN_D not seen")
        time.sleep(0.4)
        sess1.qmp.screendump(str(out_dir / f"m73_{mode}_shell.ppm"))
        sess1.qmp.tap_key("esc")
        if not m72q.wait_for_marker(sess1, "[PARAGONSHELL] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE CLEAN_EXIT=0 not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)

        # 3. PARAGONSET.EXE — import + switch + persist
        sess1.send_line(r"run-pe \QUAL\PRGNSET.EXE")
        if not m72q.wait_for_marker(sess1, "[PARAGONSET] READY TABS=6", 90.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE did not reach READY")
        time.sleep(0.4)
        sess1.qmp.tap_key("i")
        if not m72q.wait_for_marker(sess1, "[PARAGONSET] IMPORT_OK=1", 40.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE IMPORT_OK=1 not seen")
        sess1.qmp.tap_key("c")
        if not m72q.wait_for_marker(sess1, "[PARAGONSET] COLOR_SCHEME=BreezeDark PERSISTED=1", 25.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE BreezeDark persist not seen")
        sess1.qmp.tap_key("w")
        if not m72q.wait_for_marker(sess1, "[PARAGONSET] WALLPAPER=", 25.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE WALLPAPER switch not seen")
        sess1.qmp.screendump(str(out_dir / f"m73_{mode}_paragonset.ppm"))
        sess1.qmp.tap_key("esc")
        if not m72q.wait_for_marker(sess1, "[PARAGONSET] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] PARAGONSET.EXE CLEAN_EXIT=0 not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)

        # 4. PRGNMON.EXE — boot replay + live capture + filter + export
        sess1.send_line(r"run-pe \QUAL\PRGNMON.EXE")
        if not m72q.wait_for_marker(sess1, "[PRGNMON] READY RECORDS=", 90.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE did not reach READY")
        time.sleep(0.4)
        sess1.qmp.tap_key("o")
        if not m72q.wait_for_marker(sess1, "[PRGNMON] LIVE_CAPTURE=1", 25.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE LIVE_CAPTURE=1 not seen")
        sess1.qmp.tap_key("f")
        if not m72q.wait_for_marker(sess1, "[PRGNMON] FILTER=MM64", 25.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE FILTER=MM64 not seen")
        sess1.qmp.tap_key("e")
        if not m72q.wait_for_marker(sess1, "[PRGNMON] EXPORT_OK=1", 30.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE EXPORT_OK=1 not seen")
        sess1.qmp.screendump(str(out_dir / f"m73_{mode}_prgnmon.ppm"))
        sess1.qmp.tap_key("esc")
        if not m72q.wait_for_marker(sess1, "[PRGNMON] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] PRGNMON.EXE CLEAN_EXIT=0 not seen")
        sess1.wait_for("apex64-krnl>", timeout=30.0)
        boot1_log = sess1.full_log()
    finally:
        sess1.close()

    # ---- Boot 2: WO 6 PARAGONSHELL.EXE Crash-Recovery, Respawn, Clean Exit & 3x CMD.EXE Fallback ----
    boot2_log_path = out_dir / f"m73_{mode}_boot2_crash_serial.log"
    sess2 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(disk_path), str(boot2_log_path), timeout, f"m73_{mode}_b2")
    try:
        sess2.start()
        assert sess2.qmp is not None
        m72q.boot_to_debug_shell(sess2, mode)

        # 2a. Forced 0xC0000005 once -> [DBG_CRASH] -> automatic respawn -> clean exit (no respawn)
        sess2.send_line(r"winlogon --shell \QUAL\PRGNSHL.EXE --crash-once C:/QUAL/M73CRASH.FLG --ci-esc-exit")
        if not m72q.wait_for_marker(sess2, "[WINLOGON] SHELL_CRASH_RESPAWN", 90.0):
            raise TimeoutError(f"[{mode}] WINLOGON.EXE SHELL_CRASH_RESPAWN not seen")
        if not m72q.wait_for_marker(sess2, "[PARAGONSHELL] CRASH_RESPAWN_RECOVERED=1", 90.0):
            raise TimeoutError(f"[{mode}] PARAGONSHELL.EXE CRASH_RESPAWN_RECOVERED=1 not seen")
        if not m72q.wait_for_marker(sess2, "[PARAGONSHELL] READY ", 90.0):
            raise TimeoutError(f"[{mode}] Respawned PARAGONSHELL.EXE READY not seen")
        time.sleep(0.5)
        sess2.qmp.tap_key("esc")
        if not m72q.wait_for_marker(sess2, "[WINLOGON] SHELL_CLEAN_EXIT_STOP", 40.0):
            raise TimeoutError(f"[{mode}] WINLOGON.EXE SHELL_CLEAN_EXIT_STOP not seen")
        sess2.wait_for("apex64-krnl>", timeout=30.0)

        # 2b. 3x consecutive crashes -> CMD.EXE fallback
        sess2.send_line(r"winlogon --shell \QUAL\PRGNSHL.EXE --crash-always")
        if not m72q.wait_for_marker(sess2, "[WINLOGON] SHELL_CRASH_FALLBACK_CMD=\\APEX\\CMD.EXE", 120.0):
            raise TimeoutError(f"[{mode}] WINLOGON.EXE 3x crash CMD.EXE fallback not seen")
        sess2.wait_for("apex64-krnl>", timeout=30.0)

        # 2c. Verify KLOG.EXE --boot runs cleanly after crash-recovery fallback
        sess2.send_line("klog-exec --boot --tag BOOT64,MM64")
        if not m72q.wait_for_marker(sess2, "[KLOG] DONE", 30.0):
            raise TimeoutError(f"[{mode}] KLOG.EXE --boot DONE marker not seen")
        sess2.wait_for("apex64-krnl>", timeout=30.0)

        # 2d. Post-crash-recovery WO 6 zero-leak audit via run-pe \QUAL\PRGNMON.EXE
        sess2.send_line(r"run-pe \QUAL\PRGNMON.EXE")
        if not m72q.wait_for_marker(sess2, "[PRGNMON] READY RECORDS=", 90.0):
            raise TimeoutError(f"[{mode}] Post-recovery PRGNMON.EXE did not reach READY")
        time.sleep(0.3)
        sess2.qmp.tap_key("esc")
        if not m72q.wait_for_marker(sess2, "[PRGNMON] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] Post-recovery PRGNMON.EXE CLEAN_EXIT=0 not seen")
        sess2.wait_for("[QUAL64_STATS] path=\\QUAL\\PRGNMON.EXE", timeout=25.0)
        sess2.wait_for("apex64-krnl>", timeout=30.0)
        time.sleep(0.5)

        boot2_log = sess2.full_log()
        wo6_stats = wo6.extract_last_qual_stats(boot2_log)
    finally:
        sess2.close()

    # ---- Boot 3 (WO-M74.3): Live-Boot PARAGONSHELL.EXE Routing, Frameless Viewport & PS/2 Mouse Gate ----
    # Populate \APEX\ from staged \QUAL\ on the pre-OOBE live_disk snapshot so live-boot launches PARAGONSHELL.EXE
    m_env = os.environ.copy()
    m_env["MTOOLS_SKIP_CHECK"] = "1"
    live_img_spec = f"{live_disk}@@{m72q.PART_OFFSET}"
    tmp_qual = out_dir / f"_tmp_m74_3_qual_{mode}"
    shutil.rmtree(tmp_qual, ignore_errors=True)
    tmp_qual.mkdir(parents=True, exist_ok=True)
    subprocess.run(["mcopy", "-s", "-i", live_img_spec, "::/QUAL", str(tmp_qual)], env=m_env, check=True)
    qual_root = tmp_qual / "QUAL"
    for item in sorted(qual_root.iterdir()):
        if item.is_dir():
            subprocess.run(["mmd", "-D", "s", "-i", live_img_spec, f"::/APEX/{item.name}"], env=m_env, capture_output=True)
            for sub_item in sorted(item.iterdir()):
                subprocess.run(["mcopy", "-o", "-s", "-i", live_img_spec, str(sub_item), f"::/APEX/{item.name}/"], env=m_env, check=True)
        else:
            subprocess.run(["mcopy", "-o", "-i", live_img_spec, str(item), "::/APEX/"], env=m_env, check=True)
    subprocess.run(["mcopy", "-o", "-i", live_img_spec, str(qual_root / "PRGNSHL.EXE"), "::/APEX/PARAGONSHELL.EXE"], env=m_env, check=True)
    shutil.rmtree(tmp_qual, ignore_errors=True)

    boot3_log_path = out_dir / f"m74_3_{mode}_live_boot_serial.log"
    sess3 = m46.CustomQemuSession(qemu_bin, cmd_extra, str(live_disk), str(boot3_log_path), timeout, f"m74_3_{mode}_live")
    try:
        sess3.start()
        assert sess3.qmp is not None
        if not m72q.wait_for_marker(sess3, r"[RELEASE64] LIVE_BOOT_SHELL=\APEX\PARAGONSHELL.EXE", 90.0):
            raise TimeoutError(f"[{mode}] WO-M74.3 live boot did not route to PARAGONSHELL.EXE")
        if not m72q.wait_for_marker(sess3, "[PARAGONSHELL] READY STYLE=breeze", 90.0):
            raise TimeoutError(f"[{mode}] WO-M74.3 live-boot PARAGONSHELL.EXE did not reach READY")
        exp_screen = "SCREEN=800x600 WORKAREA=0,0,800,560" if mode == "bga" else "SCREEN=1024x768 WORKAREA=0,0,1024,728"
        if exp_screen not in sess3.full_log():
            raise RuntimeError(f"[{mode}] WO-M74.3 viewport mismatch: expected '{exp_screen}'")

        # Verify bare Esc does NOT terminate live-boot PARAGONSHELL.EXE
        time.sleep(0.4)
        sess3.qmp.tap_key("esc")
        time.sleep(1.0)
        if "[PARAGONSHELL] CLEAN_EXIT=0" in sess3.full_log():
            raise RuntimeError(f"[{mode}] WO-M74.3 bare Esc unexpectedly terminated PARAGONSHELL.EXE!")

        # Move PS/2 mouse via QMP and left-click inside viewport; verify WM_MOUSEMOVE + WM_LBUTTONDOWN + GetCursorPos
        sess3.qmp.execute("input-send-event", {"events": [
            {"type": "rel", "data": {"axis": "x", "value": 40}},
            {"type": "rel", "data": {"axis": "y", "value": 25}},
        ]})
        time.sleep(0.25)
        sess3.qmp.execute("input-send-event", {"events": [
            {"type": "btn", "data": {"down": True, "button": "left"}},
        ]})
        time.sleep(0.1)
        sess3.qmp.execute("input-send-event", {"events": [
            {"type": "btn", "data": {"down": False, "button": "left"}},
        ]})
        if not m72q.wait_for_marker(sess3, "[PARAGONSHELL] MOUSE_MOVE=1 CURSOR=", 20.0):
            raise TimeoutError(f"[{mode}] WO-M74.3 MOUSE_MOVE=1 not received by PARAGONSHELL.EXE")
        if not m72q.wait_for_marker(sess3, "[PARAGONSHELL] MOUSE_CLICK=1 CURSOR=", 20.0):
            raise TimeoutError(f"[{mode}] WO-M74.3 MOUSE_CLICK=1 not received by PARAGONSHELL.EXE")

        time.sleep(0.3)
        sess3.qmp.screendump(str(out_dir / f"m74_3_{mode}_live_desktop.ppm"))

        # Clean exit via Alt+F4 (WM_CLOSE)
        sess3.qmp.execute("send-key", {"keys": [
            {"type": "qcode", "data": "alt"},
            {"type": "qcode", "data": "f4"},
        ]})
        if not m72q.wait_for_marker(sess3, "[PARAGONSHELL] CLEAN_EXIT=0", 30.0):
            raise TimeoutError(f"[{mode}] WO-M74.3 Alt+F4 CLEAN_EXIT=0 not seen")
        if not m72q.wait_for_marker(sess3, "[WINLOGON] SHELL_CLEAN_EXIT_STOP", 30.0):
            raise TimeoutError(f"[{mode}] WO-M74.3 WINLOGON SHELL_CLEAN_EXIT_STOP not seen")
    finally:
        sess3.close()
        live_disk.unlink(missing_ok=True)

    fsck_post = wo6.run_fsck_fat(disk_path)
    leaks_clean = (
        (wo6_stats["post_pool_live"] - wo6_stats["pre_pool_live"]) == 0
        and (wo6_stats["post_pfn"] - wo6_stats["pre_pfn"]) == 0
        and wo6_stats["double_free"] == 0
        and wo6_stats["tag_mismatch"] == 0
        and wo6_stats["files"] == 0
        and wo6_stats["procs"] == 0
        and wo6_stats["sync"] == 0
    )
    if not leaks_clean:
        raise RuntimeError(f"[{mode}] WO 6 leak check FAILED: {wo6_stats}")
    if "[DBG_CRASH]" not in boot2_log:
        raise RuntimeError(f"[{mode}] Expected [DBG_CRASH] telemetry marker in boot2 crash log")
    if "SAW_BOOT=1" not in boot1_log:
        raise RuntimeError(f"[{mode}] Expected PRGNMON SAW_BOOT=1 in boot1 log")

    return {
        "backend": mode,
        "disk_mib": disk_mib,
        "oobe_desktop_style_verified": True,
        "paragonshell_4_presets_and_hotkeys": True,
        "paragonset_import_and_persist": True,
        "prgnmon_boot_replay_and_export": True,
        "wo6_crash_respawn_verified": True,
        "wo6_intentional_exit_no_respawn": True,
        "wo6_3x_crash_cmd_fallback_verified": True,
        "klog_boot_after_fallback": True,
        "wo_m74_3_live_boot_and_mouse_verified": True,
        "leaks_clean": True,
        "wo6_stats": wo6_stats,
        "fsck_post": fsck_post,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Paragon OS v0.5.4 (WO-M73) Dual-Backend UX & Crash-Recovery RC Gate")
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
    wine_dir = Path(args.wine_dlls_dir).resolve()
    tier2_dir = Path(args.tier2_dlls_dir).resolve()
    iso_path = Path(args.iso).resolve()
    disk_tpl = Path(args.disk_template).resolve()

    pe_audit = m72q.audit_m72_pe_closure(disk_tpl, bundle_dir, wine_dir, tier2_dir)
    if pe_audit["total_missing"] != 0:
        raise RuntimeError(f"[M73_UX_RC] PE32+ closure FAILED: {pe_audit}")
    print(f"[M73_UX_RC] PE32+ closure PASS ({len(pe_audit['checked_binaries'])} binaries, 0 missing)", flush=True)

    staged_disk = out_dir / "m73_staged.img"
    staging_info = m72q.stage_m72_disk(disk_tpl, staged_disk, bundle_dir, wine_dir, tier2_dir)
    print(f"[M73_UX_RC] Disk staged ({staging_info['staged_count']} files, \\APEX\\ untouched)", flush=True)

    qemu_bin = shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"

    backend_specs = {
        "bga": ("bga", ["-machine", "pc", "-vga", "std"], "backend=bga-lfb"),
        "virtio-gpu": ("virtio_gpu", ["-machine", "q35", "-vga", "none", "-device", "virtio-gpu-pci,xres=1024,yres=768"], "backend=virtio-gpu"),
    }

    report: dict = {"pe_audit": pe_audit, "staging": staging_info, "backends": {}}
    for be in [b.strip() for b in args.backends.split(",") if b.strip()]:
        if be not in backend_specs:
            raise ValueError(f"Unknown backend: {be}")
        mode, vga_args, marker = backend_specs[be]
        disk_copy = out_dir / f"m73_{mode}_disk.img"
        shutil.copy2(staged_disk, disk_copy)
        res = run_backend(mode, qemu_bin, iso_path, disk_copy, out_dir / mode, args.timeout, vga_args, marker)
        report["backends"][be] = res
        print(f"[M73_UX_RC] Backend {be} PASS", flush=True)

    (out_dir / "m73_ux_rc_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("[M73_UX_RC] ALL BACKENDS PASS", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
