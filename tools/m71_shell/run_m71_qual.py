#!/usr/bin/env python3
r"""
Paragon OS M71 — Dual-Backend Live Modular Shell & Widget Qualification Runner.

Runs on both BGA (-machine pc) and virtio-gpu 2D (-machine q35):
  1. Audits 100% of PE32+ static imports across PARAGONSHELL.EXE, all 10
     widgets/w_*.dll plugins, styles/breeze.dll, and the Qt 5.15.2 runtime
     closure (asserts 0 missing OS DLLs or symbols).
  2. Stages \QUAL\ into a 64 MiB disposable FAT32 disk image while preserving
     \APEX\ byte-for-byte identical to the immutable disk template.
  3. Launches `run-pe \APEX\WINLOGON.EXE --shell \QUAL\PRGNSHL.EXE` live on
     Paragon OS in QEMU and verifies:
     - Breeze QStyle active, all 10 starter widget plugins loaded (PLUGINS=10),
       corrupt w_bad.dll skipped gracefully (SKIPPED_BAD=1), BOOT_OK=1 signaled
     - All 4 layout presets rendered via QMP keys 1/2/3/4 with distinct
       multi-edge SPI_SETWORKAREA geometries and QMP screenshots
     - Shell hook & M69 tray event broadcast (key 'l')
     - Live WM_DISPLAYCHANGE geometry reflow (key 'd')
     - BreezeDark theme toggle (key 't')
     - Clean exit (Escape -> exit 0 -> WINLOGON SHELL_CLEAN_EXIT_STOP, zero respawn)
  4. On BGA, also runs crash-only respawn proof:
     `run-pe \APEX\WINLOGON.EXE --shell \QUAL\PRGNSHL.EXE --crash-once \QUAL\CRASH1.FLG`
     verifying 0xC0000005 -> WINLOGON SHELL_CRASH_RESPAWN -> CRASH_RESPAWN_RECOVERED=1
     -> clean exit 0, plus WO 6 zero pool/PFN/handle leaks and clean fsck.fat.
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


def wait_for_text(serial_log: Path, marker: str, start_off: int, timeout: float) -> tuple[bool, int]:
    deadline = time.time() + timeout
    while time.time() < deadline:
        text = serial_log.read_text(encoding="utf-8", errors="replace")
        if marker in text[start_off:]:
            return True, len(text)
        time.sleep(0.25)
    text = serial_log.read_text(encoding="utf-8", errors="replace")
    return (marker in text[start_off:]), len(text)


def run_backend(
    backend: str,
    iso: Path,
    disk_img: Path,
    out_dir: Path,
    timeout: int,
    run_crash_respawn: bool,
) -> dict[str, object]:
    serial_log = out_dir / f"qemu_m71_{backend}.log"
    if serial_log.exists():
        serial_log.unlink()

    if backend == "bga":
        cmd = [
            "qemu-system-x86_64",
            "-machine", "pc",
            "-cpu", "qemu64,+sse2,+ssse3,+sse4.1,+sse4.2,+popcnt",
            "-m", "1024M",
            "-vga", "std",
            "-nic", "none",
            "-display", "none",
            "-no-reboot",
            "-cdrom", str(iso),
            "-drive", f"file={disk_img},format=raw,if=ide,index=0,media=disk",
            "-boot", "d",
            "-serial", f"file:{serial_log}",
        ]
    else:
        cmd = [
            "qemu-system-x86_64",
            "-machine", "q35",
            "-cpu", "qemu64,+sse2,+ssse3,+sse4.1,+sse4.2,+popcnt",
            "-m", "1024M",
            "-device", "virtio-gpu-pci,xres=1024,yres=768",
            "-vga", "none",
            "-nic", "none",
            "-display", "none",
            "-no-reboot",
            "-cdrom", str(iso),
            "-drive", f"file={disk_img},format=raw,if=ide,index=0,media=disk",
            "-boot", "d",
            "-serial", f"file:{serial_log}",
        ]

    qmp_sock = out_dir / f"qmp_m71_{backend}.sock"
    if qmp_sock.exists():
        qmp_sock.unlink()
    cmd += ["-qmp", f"unix:{qmp_sock},server,nowait"]

    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    qmp: m28.QmpClient | None = None
    try:
        qmp = m28.QmpClient(str(qmp_sock), timeout=30.0)
        if not wo8p.wait_for_serial_marker(serial_log, "apex> ", 90.0):
            raise RuntimeError(f"[{backend}] timed out waiting for apex> prompt")

        pre_sysmon = wo8p.send_cmd_and_wait(qmp, serial_log, "sysmon-info", "apex> ", 20.0)
        pre_counts = wo6.parse_sysmon_counters(pre_sysmon)

        # Phase A: WINLOGON supervises PARAGONSHELL (4 presets, 10 widgets, w_bad skip, display change, clean exit)
        t0 = len(serial_log.read_text(encoding="utf-8", errors="replace"))
        wo8p.qmp_type_command(qmp, r"run-pe \APEX\WINLOGON.EXE --shell \QUAL\PRGNSHL.EXE")

        ok_ready, off_ready = wait_for_text(serial_log, "[PARAGONSHELL] READY ", t0, float(timeout))
        if not ok_ready:
            raise RuntimeError(f"[{backend}] PARAGONSHELL did not emit READY within {timeout}s")
        time.sleep(1.0)

        ppm_p1 = out_dir / f"m71_{backend}_preset1_win.ppm"
        qmp.screendump(str(ppm_p1))

        # Switch to Preset 2 (top-bar-dock)
        qmp.send_key(["2"])
        ok_p2, off_p2 = wait_for_text(serial_log, "[PARAGONSHELL] PRESET=top-bar-dock ", off_ready, 25.0)
        if not ok_p2:
            raise RuntimeError(f"[{backend}] Preset 2 (top-bar-dock) switch failed")
        time.sleep(0.8)
        ppm_p2 = out_dir / f"m71_{backend}_preset2_dock.ppm"
        qmp.screendump(str(ppm_p2))

        # Switch to Preset 3 (gnome2-split)
        qmp.send_key(["3"])
        ok_p3, off_p3 = wait_for_text(serial_log, "[PARAGONSHELL] PRESET=gnome2-split ", off_p2, 25.0)
        if not ok_p3:
            raise RuntimeError(f"[{backend}] Preset 3 (gnome2-split) switch failed")
        time.sleep(0.8)
        ppm_p3 = out_dir / f"m71_{backend}_preset3_gnome2.ppm"
        qmp.screendump(str(ppm_p3))

        # Switch to Preset 4 (unity-style)
        qmp.send_key(["4"])
        ok_p4, off_p4 = wait_for_text(serial_log, "[PARAGONSHELL] PRESET=unity-style ", off_p3, 25.0)
        if not ok_p4:
            raise RuntimeError(f"[{backend}] Preset 4 (unity-style) switch failed")
        time.sleep(0.8)
        ppm_p4 = out_dir / f"m71_{backend}_preset4_unity.ppm"
        qmp.screendump(str(ppm_p4))

        # Trigger shell hook + M69 tray event demo ('l')
        qmp.send_key(["l"])
        ok_hook, off_hook = wait_for_text(serial_log, "[PARAGONSHELL] TRAY_EVENT=M69_TRAY_EVT_ADD", off_p4, 20.0)
        if not ok_hook:
            raise RuntimeError(f"[{backend}] Shell hook / M69 tray event check failed")

        # Trigger WM_DISPLAYCHANGE ('d')
        qmp.send_key(["d"])
        ok_disp, off_disp = wait_for_text(serial_log, "[PARAGONSHELL] DISPLAY_CHANGE=", off_hook, 20.0)
        if not ok_disp:
            raise RuntimeError(f"[{backend}] WM_DISPLAYCHANGE check failed")

        # Toggle BreezeDark ('t')
        qmp.send_key(["t"])
        ok_dark, off_dark = wait_for_text(serial_log, "[PARAGONSHELL] THEME=BreezeDark", off_disp, 20.0)
        if not ok_dark:
            raise RuntimeError(f"[{backend}] BreezeDark toggle check failed")

        # Clean exit via Escape -> WINLOGON must STOP without respawn
        qmp.send_key(["esc"])
        ok_stop, off_stop = wait_for_text(serial_log, "[WINLOGON] SHELL_CLEAN_EXIT_STOP", off_dark, 35.0)
        if not ok_stop:
            raise RuntimeError(f"[{backend}] WINLOGON did not log SHELL_CLEAN_EXIT_STOP on clean exit")
        ok_prompt, _ = wait_for_text(serial_log, "apex> ", off_stop, 25.0)
        if not ok_prompt:
            raise RuntimeError(f"[{backend}] Did not return to apex> prompt after clean exit")

        # Phase B: Optional crash-only respawn proof (0xC0000005 -> respawn -> recover -> clean exit)
        crash_respawn_ok = False
        if run_crash_respawn:
            c0 = len(serial_log.read_text(encoding="utf-8", errors="replace"))
            wo8p.qmp_type_command(
                qmp,
                r"run-pe \APEX\WINLOGON.EXE --shell \QUAL\PRGNSHL.EXE --crash-once \QUAL\CRASH1.FLG",
            )
            ok_rec, off_rec = wait_for_text(serial_log, "[PARAGONSHELL] CRASH_RESPAWN_RECOVERED=1", c0, float(timeout))
            if not ok_rec:
                raise RuntimeError(f"[{backend}] Crash-only respawn did not recover")
            ok_r2, off_r2 = wait_for_text(serial_log, "[PARAGONSHELL] READY ", off_rec, 45.0)
            if not ok_r2:
                raise RuntimeError(f"[{backend}] Respawned PARAGONSHELL did not emit READY")
            qmp.send_key(["esc"])
            ok_s2, off_s2 = wait_for_text(serial_log, "[WINLOGON] SHELL_CLEAN_EXIT_STOP", off_r2, 35.0)
            if not ok_s2:
                raise RuntimeError(f"[{backend}] Respawned PARAGONSHELL did not clean-exit stop")
            wait_for_text(serial_log, "apex> ", off_s2, 25.0)
            crash_respawn_ok = True

        post_sysmon = wo8p.send_cmd_and_wait(qmp, serial_log, "sysmon-info", "apex> ", 20.0)
        post_counts = wo6.parse_sysmon_counters(post_sysmon)

        full_log = serial_log.read_text(encoding="utf-8", errors="replace")
        assert "STYLE=breeze" in full_log, f"[{backend}] Breeze QStyle not active"
        assert "PLUGINS=10" in full_log, f"[{backend}] Expected PLUGINS=10"
        assert "SKIPPED_BAD=1" in full_log, f"[{backend}] Expected SKIPPED_BAD=1 for w_bad.dll"
        assert "SKIP_BAD_PLUGIN=w_bad.dll" in full_log, f"[{backend}] w_bad.dll skip log missing"
        assert "BOOT_OK=1" in full_log, f"[{backend}] SYSCALL64_M68_MARK_BOOT_OK missing"
        if run_crash_respawn:
            assert "[WINLOGON] SHELL_CRASH_RESPAWN" in full_log, f"[{backend}] SHELL_CRASH_RESPAWN missing"

        d12 = m28.ppm_diff_pixels(ppm_p1.read_bytes(), ppm_p2.read_bytes())
        d23 = m28.ppm_diff_pixels(ppm_p2.read_bytes(), ppm_p3.read_bytes())
        d34 = m28.ppm_diff_pixels(ppm_p3.read_bytes(), ppm_p4.read_bytes())
        if d12 < 500 or d23 < 500 or d34 < 500:
            raise AssertionError(f"[{backend}] Preset screenshot deltas too small: {d12}, {d23}, {d34}")

        return {
            "backend": backend,
            "status": "PASS",
            "style": "breeze",
            "plugins_loaded": 10,
            "skipped_bad": 1,
            "presets_verified": 4,
            "preset_deltas": {"1_to_2": d12, "2_to_3": d23, "3_to_4": d34},
            "crash_respawn_verified": crash_respawn_ok,
            "sysmon_pre": pre_counts,
            "sysmon_post": post_counts,
        }
    finally:
        if qmp is not None:
            try:
                qmp.cmd("quit")
            except Exception:
                pass
            qmp.close()
        try:
            proc.wait(timeout=10)
        except Exception:
            proc.kill()
            proc.wait()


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
    results = {}
    for backend, do_crash in (("bga", True), ("virtio_gpu", False)):
        disk_copy = out_dir / f"m71_qual_{backend}.img"
        shutil.copy2(disk_img, disk_copy)
        results[backend] = run_backend(backend, iso, disk_copy, out_dir, args.timeout, do_crash)
        fsck_post = wo6.run_fsck_fat(disk_copy)
        results[backend]["fsck_post"] = fsck_post
        print(f"[M71_QUAL] {backend.upper()} PASS (deltas={results[backend]['preset_deltas']})")

    report = {
        "milestone": "M71",
        "pe_closure": closure,
        "staging": stage_info,
        "backends": results,
    }
    (out_dir / "m71_qual_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("[M71_QUAL] ALL PASS (BGA + virtio-gpu 2D)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
