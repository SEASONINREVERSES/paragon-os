#!/usr/bin/env python3
"""
Paragon OS Milestone 68.4 — Dual-Firmware 3-VM End-to-End Install & OOBE Qualification.

Qualifies an exact immutable hybrid BIOS+UEFI release ISO (or builds one from build/amd64)
across two firmware matrices and three boot stages per matrix:

  Matrix A — Legacy BIOS (pc, IDE ATA + ATAPI, BGA 800x600):
    1. Zero-write cancel (Esc on Confirm page -> blank disk SHA-256 unchanged)
    2. VM 1: Boot immutable ISO -> GRUB hotkey 'i' -> 6-page GUI installer -> ACPI S5 shutdown
             + MBR & fsck.fat -n verification
    3. VM 2 (ISO detached): First boot from installed disk -> OobeComplete=0 -> online OOBE
             (RTL8139 SLIRP) -> atomic SYSTEM.HIV flush -> PRGNDESK.EXE READY
    4. VM 3 (ISO detached): Cold reboot -> OobeComplete=1 (OOBE skipped) -> PRGNDESK.EXE READY
             + KLOG.EXE --boot + klog-flush -> verify \\APEX\\NTBTLOG.TXT on FAT32 partition

  Matrix B — UEFI OVMF (q35, UEFI GOP, AHCI + NVMe):
    1. VM 1 (AHCI): Boot immutable ISO via OVMF -> GRUB hotkey 'i' -> 6-page GUI installer
             -> UEFI GOP verified + GPT (sgdisk --verify) + fsck.fat -n clean
    2. VM 2 (ISO detached, -nic none): Offline OOBE -> PRGNDESK.EXE READY
    3. VM 3 (ISO detached, -nic none): Cold reboot -> GRUB hotkey 'v' (Verbose Boot / SOS)
             -> [FBCON] VERBOSE_BOOT_ACTIVE + vram_readbacks=0 + OOBE skipped + PRGNDESK.EXE READY
    4. Matrix B2 (NVMe): Boot immutable ISO -> install to blank NVMe target -> GPT + fsck.fat -n
             -> ISO detached boot verifying OobeComplete=0 + SESSION_HANDOFF_OK

  Invariance:
    - Verifies pre- and post-qualification SHA-256 of the immutable ISO are identical.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import select
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
sys.path.insert(0, str(SCRIPT_DIR))
sys.path.insert(0, str(REPO_ROOT / "tools"))

import run_m68_2_qual as m68_2  # noqa: E402
import run_m68_3_qual as m68_3  # noqa: E402


def read_repo_version() -> str:
    vp = REPO_ROOT / "VERSION"
    return vp.read_text(encoding="utf-8").strip() if vp.is_file() else "0.5.4.2"


def wait_for_any_token(
    proc: subprocess.Popen,
    buf: bytearray,
    tokens: tuple[str, ...],
    timeout: float,
    start_pos: int = 0,
) -> tuple[str, int]:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            rem = proc.stdout.read() if proc.stdout else b""
            if rem:
                buf.extend(rem)
            txt = buf.decode("utf-8", errors="replace")
            for tok in tokens:
                idx = txt.find(tok, start_pos)
                if idx != -1:
                    return tok, idx + len(tok)
            break
        rlist, _, _ = select.select([proc.stdout], [], [], 0.15)
        if rlist:
            chunk = os.read(proc.stdout.fileno(), 4096)
            if chunk:
                buf.extend(chunk)
        txt = buf.decode("utf-8", errors="replace")
        for tok in tokens:
            idx = txt.find(tok, start_pos)
            if idx != -1:
                return tok, idx + len(tok)
    raise RuntimeError(
        f"Timeout waiting for any of {tokens}. Tail:\n"
        + buf.decode("utf-8", errors="replace")[-1500:]
    )


def send_grub_hotkey(proc: subprocess.Popen, buf: bytearray, hotkey: str, timeout: float = 30.0) -> int:
    _, pos = wait_for_any_token(
        proc,
        buf,
        ("GNU GRUB", "Paragon OS v", "Graphical Installer", "Verbose Boot", "Diagnostic Serial Shell"),
        timeout=timeout,
    )
    time.sleep(0.15)
    assert proc.stdin is not None
    proc.stdin.write(hotkey.encode("ascii"))
    proc.stdin.flush()
    return pos


def drive_gui_installer_with_hotkey(
    qemu_args: list[str],
    work_dir: Path,
    out_dir: Path,
    tag: str,
    grub_hotkey: str = "i",
    do_cancel_only: bool = False,
    timeout: float = 120.0,
) -> str:
    qmp_sock = work_dir / f"qmp_{tag}.sock"
    if qmp_sock.exists():
        qmp_sock.unlink()
    cmd = ["qemu-system-x86_64"] + qemu_args + [
        "-qmp", f"unix:{qmp_sock},server,nowait",
        "-serial", "stdio",
        "-display", "none",
        "-no-reboot",
    ]
    proc = subprocess.Popen(
        cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    buf = bytearray()
    sock = None
    try:
        sock = m68_3.qmp_connect(qmp_sock, timeout=20.0)
        if grub_hotkey:
            send_grub_hotkey(proc, buf, grub_hotkey, timeout=30.0)

        m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=1_WELCOME", 45.0)
        m68_3.qmp_send_key(sock, "ret")
        m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=2_DISK_SELECT", 15.0)
        m68_3.qmp_send_key(sock, "ret")
        m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=3_PARTITION", 15.0)
        m68_3.qmp_send_key(sock, "ret")
        m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=4_CONFIRM", 15.0)

        if do_cancel_only:
            m68_3.qmp_send_key(sock, "esc")
            m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] CANCEL_ZERO_WRITE", 15.0)
            m68_3.qmp_cmd(sock, "quit")
            proc.wait(timeout=10)
            return buf.decode("utf-8", errors="replace")

        m68_3.qmp_send_key(sock, "spc")
        time.sleep(0.25)
        m68_3.qmp_send_key(sock, "ret")
        m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] INSTALL_COMPLETE outcome=SUCCESS", timeout)
        m68_3.wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=6_RESULT", 15.0)
        m68_3.qmp_screendump(sock, out_dir / f"{tag}_complete.ppm")

        m68_3.qmp_send_key(sock, "s")
        proc.wait(timeout=20)
        return buf.decode("utf-8", errors="replace")
    finally:
        if sock:
            try:
                sock.close()
            except Exception:
                pass
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)


def run_installed_boot(
    qemu_args: list[str],
    commands: list[tuple[str, str]],
    work_dir: Path,
    out_dir: Path,
    tag: str,
    grub_hotkey: str | None = None,
    screendump_after_step: int | None = None,
    timeout: float = 90.0,
) -> str:
    qmp_sock = work_dir / f"qmp_{tag}.sock"
    if qmp_sock.exists():
        qmp_sock.unlink()
    cmd = ["qemu-system-x86_64"] + qemu_args + [
        "-qmp", f"unix:{qmp_sock},server,nowait",
        "-serial", "stdio",
        "-display", "none",
        "-no-reboot",
    ]
    proc = subprocess.Popen(
        cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    buf = bytearray()
    sock = None
    try:
        sock = m68_3.qmp_connect(qmp_sock, timeout=20.0)
        pos = 0
        if grub_hotkey:
            pos = send_grub_hotkey(proc, buf, grub_hotkey, timeout=30.0)
        for idx, (wait_tok, send_line) in enumerate(commands):
            pos = m68_3.wait_for_marker(proc, buf, wait_tok, timeout, pos)
            if screendump_after_step is not None and idx == screendump_after_step:
                m68_3.qmp_screendump(sock, out_dir / f"{tag}.ppm")
            if send_line:
                if send_line.startswith("@QMP:"):
                    time.sleep(0.35)
                    qspec = send_line[5:]
                    if "+" in qspec:
                        keys = [{"type": "qcode", "data": k} for k in qspec.split("+")]
                        m68_3.qmp_cmd(sock, "send-key", {"keys": keys})
                        time.sleep(0.25)
                    else:
                        m68_3.qmp_send_key(sock, qspec)
                else:
                    assert proc.stdin is not None
                    proc.stdin.write((send_line + "\n").encode("utf-8"))
                    proc.stdin.flush()
        time.sleep(0.5)
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
        return buf.decode("utf-8", errors="replace")
    finally:
        if sock:
            try:
                sock.close()
            except Exception:
                pass
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)


def verify_ntbtlog_on_mbr_disk(disk_path: Path) -> int:
    hdr = disk_path.read_bytes()[:512]
    fat_off = 0
    if hdr[82:87] != b"FAT32" and hdr[510:512] == b"\x55\xaa":
        p1_lba = struct.unpack_from("<I", hdr, 446 + 8)[0]
        if p1_lba > 0:
            fat_off = p1_lba * 512
    img_spec = f"{disk_path}@@{fat_off}" if fat_off else str(disk_path)
    m_env = os.environ.copy()
    m_env["MTOOLS_SKIP_CHECK"] = "1"
    mdir = subprocess.run(
        ["mdir", "-i", img_spec, "::/APEX"],
        capture_output=True, text=True, check=True, env=m_env,
    ).stdout
    if "NTBTLOG  TXT" not in mdir and "NTBTLOG.TXT" not in mdir:
        raise RuntimeError(f"NTBTLOG.TXT missing in installed ::/APEX:\n{mdir}")
    btlog = subprocess.run(
        ["mtype", "-i", img_spec, "::/APEX/NTBTLOG.TXT"],
        capture_output=True, text=True, check=True, env=m_env,
    ).stdout
    if "Paragon OS Boot Log" not in btlog or "[BOOT64]" not in btlog:
        raise RuntimeError(f"NTBTLOG.TXT content incomplete ({len(btlog)}B)")
    return len(btlog)


def check_markers(log: str, markers: list[str], label: str) -> list[str]:
    return [f"{label}: missing marker {m!r}" for m in markers if m not in log]


def build_local_hybrid_iso(work_dir: Path, version: str) -> Path:
    import build_release_bundle as brb  # noqa: E402

    grub_prefix, core_img, efi_img = m68_2.build_grub_bootloaders(work_dir)
    pkg_dir = work_dir / "pkg"
    subprocess.run(
        [
            sys.executable,
            str(REPO_ROOT / "tools" / "mkinstallpkg.py"),
            "--repo-root", str(REPO_ROOT),
            "--build-dir", str(REPO_ROOT / "build" / "amd64"),
            "--out-dir", str(pkg_dir),
            "--version", version,
            "--grub-prefix", str(grub_prefix),
            "--grub-core-img", str(core_img),
            "--efi-bootx64", str(efi_img),
        ],
        check=True,
    )
    iso_out = work_dir / f"paragon-m68-4-v{version}.iso"
    brb.build_iso(
        REPO_ROOT / "build" / "amd64" / "apex_krnl64.elf",
        iso_out,
        repo_root=REPO_ROOT,
        install_pkg_dir=pkg_dir,
    )
    return iso_out


def self_test() -> int:
    ver = read_repo_version()
    sample_oobe = (
        f"[CM64] Setup OobeComplete=0\n"
        f"[WINLOGON] OobeComplete=0 -> launching \\APEX\\OOBE.EXE\n"
        f"[OOBE] STEP=1_WELCOME version={ver}\n"
        f"[OOBE] STEP=2_IDENTITY host=PARAGON-BIOS user=PARAGON\n"
        f"[OOBE] STEP=3_DISPLAY_REGION res=1024x768 tz=UTC-8\n"
        f"[OOBE] STEP=4_NETWORK_FINISH net=online\n"
        f"[OOBE] COMPLETE user=PARAGON host=PARAGON-BIOS res=1024x768 net=online\n"
        f"[PARAGONDESK] READY workarea=1024x728 boot_ok=1 res=1024x768 user=PARAGON host=PARAGON-BIOS\n"
    )
    errs = check_markers(
        sample_oobe,
        [
            "[CM64] Setup OobeComplete=0",
            f"[OOBE] STEP=1_WELCOME version={ver}",
            "[OOBE] COMPLETE user=PARAGON host=PARAGON-BIOS res=1024x768 net=online",
            "[PARAGONDESK] READY workarea=1024x728 boot_ok=1 res=1024x768 user=PARAGON host=PARAGON-BIOS",
        ],
        "self_test_ok",
    )
    assert not errs, f"Expected pass, got {errs}"
    errs2 = check_markers(sample_oobe.replace("net=online", "net=offline"), ["net=online"], "self_test_neg")
    assert len(errs2) == 1
    print(f"[M68_4_E2E_SELF_TEST] PASS (version={ver})")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Paragon OS M68.4 Dual-Firmware 3-VM E2E Qualification")
    ap.add_argument("--iso", default="", help="Path to exact immutable RC ISO (builds local hybrid ISO if omitted)")
    ap.add_argument("--out-dir", default="build/amd64/m68-4-e2e", help="Output directory for logs, report, and screenshots")
    ap.add_argument("--timeout", type=float, default=120.0, help="Per-install timeout in seconds")
    ap.add_argument("--expect-paragonshell", action="store_true", help="WO-M74.1 fail-closed exact-ISO check: prove installed disk boots directly into PARAGONSHELL.EXE + Breeze + 10 widgets + PARAGONSET + PRGNMON with zero side-loading")
    ap.add_argument("--self-test", action="store_true", help="Run offline self-test")
    args = ap.parse_args()

    if args.self_test:
        return self_test()

    version = read_repo_version()
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    ovmf_info = m68_2.find_ovmf()
    if not ovmf_info or not ovmf_info[2]:
        raise RuntimeError("OVMF pflash firmware not found on host")
    _, ovmf_code, ovmf_vars_src = ovmf_info

    work = Path(tempfile.mkdtemp(prefix="paragon_m68_4_e2e_"))
    report: dict = {"version": version, "matrices": {}}
    try:
        if args.iso:
            iso_path = Path(args.iso).resolve()
            if not iso_path.is_file():
                raise FileNotFoundError(f"Immutable ISO not found: {iso_path}")
        else:
            iso_path = build_local_hybrid_iso(work, version)

        iso_sha_before = m68_2.sha256_file(iso_path)
        report["iso_path"] = str(iso_path)
        report["iso_sha256_before"] = iso_sha_before
        print(f"[M68_4] Qualifying ISO: {iso_path.name} (sha256={iso_sha_before[:16]}...)", flush=True)

        # =====================================================================
        # MATRIX A: Legacy BIOS (pc, IDE ATA + ATAPI, BGA 800x600) — 3-VM E2E
        # =====================================================================
        print("\n=== Matrix A: Legacy BIOS (pc, IDE ATA/ATAPI) 3-VM E2E ===", flush=True)
        disk_bios = work / "bios_ata.img"
        m68_2.create_blank_disk(disk_bios, 512 if args.expect_paragonshell else 256)
        sha_blank = m68_2.sha256_file(disk_bios)

        bios_inst_args = [
            "-machine", "pc", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-drive", f"file={disk_bios},format=raw,if=ide,index=0,media=disk",
            "-drive", f"file={iso_path},format=raw,if=ide,index=2,media=cdrom,readonly=on",
            "-boot", "order=d",
        ]
        log_a0 = drive_gui_installer_with_hotkey(
            bios_inst_args, work, out_dir, "m68_4_bios_cancel", grub_hotkey="i", do_cancel_only=True, timeout=args.timeout
        )
        (out_dir / "matrix_a_cancel.log").write_text(log_a0, encoding="utf-8")
        if m68_2.sha256_file(disk_bios) != sha_blank:
            raise RuntimeError("Matrix A: zero-write cancel modified blank disk!")
        print("  [PASS] A0: Zero-write cancel preserved blank disk SHA-256", flush=True)

        log_a1 = drive_gui_installer_with_hotkey(
            bios_inst_args, work, out_dir, "m68_4_bios_install", grub_hotkey="i", do_cancel_only=False, timeout=args.timeout
        )
        (out_dir / "matrix_a_vm1_install.log").write_text(log_a1, encoding="utf-8")
        m68_2.verify_mbr_and_fat(disk_bios, work, "m68_4_bios_ata")
        print("  [PASS] A1 (VM1): BIOS GUI install + MBR + fsck.fat -n clean", flush=True)

        bios_boot_args = [
            "-machine", "pc", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-netdev", "user,id=n0", "-device", "rtl8139,netdev=n0",
            "-drive", f"file={disk_bios},format=raw,if=ide,index=0,media=disk",
            "-boot", "order=c",
        ]
        if args.expect_paragonshell:
            log_a2 = run_installed_boot(
                bios_boot_args,
                [
                    ("[PARAGONSHELL] READY STYLE=breeze", "@QMP:alt+f4"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", r"winlogon --shell \APEX\PARAGONSET.EXE"),
                    ("[PARAGONSET] READY TABS=6", "@QMP:esc"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", r"winlogon --shell \APEX\PRGNMON.EXE"),
                    ("[PRGNMON] READY RECORDS=", "@QMP:esc"),
                    ("[PRGNMON] CLEAN_EXIT=0", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_bios_vm2_oobe",
                screendump_after_step=0,
                timeout=max(120.0, args.timeout),
            )
            (out_dir / "matrix_a_vm2_oobe.log").write_text(log_a2, encoding="utf-8")
            errs = check_markers(
                log_a2,
                [
                    "[CM64] Setup OobeComplete=0",
                    "[WINLOGON] OobeComplete=0 -> launching \\APEX\\OOBE.EXE",
                    f"[OOBE] STEP=1_WELCOME version={version}",
                    "[OOBE] STEP=4_NETWORK_FINISH net=online",
                    "[OOBE] COMPLETE ",
                    "[PARAGONSHELL] READY STYLE=breeze",
                    "PLUGINS=10 SKIPPED_BAD=0",
                    "[PARAGONSET] READY TABS=6",
                    "[PARAGONSET] CLEAN_EXIT=0",
                    "[PRGNMON] READY RECORDS=",
                    "[PRGNMON] CLEAN_EXIT=0",
                ],
                "Matrix A VM2 (Exact-ISO PARAGONSHELL)",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
            if "[WINLOGON] PARAGONSHELL_ABSENT" in log_a2:
                raise RuntimeError("Matrix A VM2: WINLOGON fell back to PRGNDESK instead of booting PARAGONSHELL.EXE!")
            print("  [PASS] A2 (VM2, ISO detached, zero side-loading): Online OOBE -> PARAGONSHELL (Breeze, 10 widgets) + PARAGONSET + PRGNMON", flush=True)

            log_a3 = run_installed_boot(
                bios_boot_args,
                [
                    ("[PARAGONSHELL] READY STYLE=breeze", "@QMP:alt+f4"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "klog"),
                    ("[INFO][BOOT64]", ""),
                    ("apex64-krnl>", "klog-flush"),
                    ("[KLOG64] NTBTLOG_FLUSH ok=1", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_bios_vm3_reboot",
                timeout=max(120.0, args.timeout),
            )
            (out_dir / "matrix_a_vm3_reboot.log").write_text(log_a3, encoding="utf-8")
            errs = check_markers(
                log_a3,
                [
                    "[CM64] Setup OobeComplete=1",
                    "[WINLOGON] OOBE_SKIPPED OobeComplete=1",
                    "[PARAGONSHELL] READY STYLE=breeze",
                    "PLUGINS=10 SKIPPED_BAD=0",
                    "[INFO][BOOT64]",
                    "[KLOG64] NTBTLOG_FLUSH ok=1",
                ],
                "Matrix A VM3 (Exact-ISO PARAGONSHELL)",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
        else:
            log_a2 = run_installed_boot(
                bios_boot_args,
                [
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "winlogon --host=PARAGON-BIOS --user=PARAGON --res=1024x768 --tz=UTC-8 --theme=BreezeDark --layout=top-bar-dock"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_bios_vm2_oobe",
                screendump_after_step=2,
            )
            (out_dir / "matrix_a_vm2_oobe.log").write_text(log_a2, encoding="utf-8")
            errs = check_markers(
                log_a2,
                [
                    "[CM64] Setup OobeComplete=0",
                    "[WINLOGON] OobeComplete=0 -> launching \\APEX\\OOBE.EXE",
                    f"[OOBE] STEP=1_WELCOME version={version}",
                    "[OOBE] STEP=3B_DESKTOP_STYLE theme=BreezeDark layout=top-bar-dock panels_json=1",
                    "[OOBE] STEP=4_NETWORK_FINISH net=online",
                    "[OOBE] COMPLETE user=PARAGON host=PARAGON-BIOS res=1024x768 net=online",
                    "[PARAGONDESK] READY workarea=1024x728 boot_ok=1 res=1024x768 user=PARAGON host=PARAGON-BIOS",
                ],
                "Matrix A VM2",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
            print("  [PASS] A2 (VM2, ISO detached): Online OOBE -> SYSTEM.HIV flush -> PRGNDESK READY", flush=True)

            log_a3 = run_installed_boot(
                bios_boot_args,
                [
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "klog"),
                    ("[INFO][BOOT64]", ""),
                    ("apex64-krnl>", "klog-flush"),
                    ("[KLOG64] NTBTLOG_FLUSH ok=1", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_bios_vm3_reboot",
            )
            (out_dir / "matrix_a_vm3_reboot.log").write_text(log_a3, encoding="utf-8")
            errs = check_markers(
                log_a3,
                [
                    "[CM64] Setup OobeComplete=1",
                    "[WINLOGON] OOBE_SKIPPED OobeComplete=1",
                    "[PARAGONDESK] READY workarea=1024x728 boot_ok=1 res=1024x768 user=PARAGON host=PARAGON-BIOS",
                    "[INFO][BOOT64]",
                    "[KLOG64] NTBTLOG_FLUSH ok=1",
                ],
                "Matrix A VM3",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
        ntbtlog_bytes = verify_ntbtlog_on_mbr_disk(disk_bios)
        print(f"  [PASS] A3 (VM3, ISO detached): Auto-logon + KLOG.EXE + NTBTLOG.TXT ({ntbtlog_bytes}B)", flush=True)
        report["matrices"]["bios_ide_3vm"] = {"status": "PASS", "ntbtlog_bytes": ntbtlog_bytes}

        # =====================================================================
        # MATRIX B: UEFI OVMF (q35, UEFI GOP, AHCI) — 3-VM E2E + Verbose Boot
        # =====================================================================
        print("\n=== Matrix B: UEFI OVMF (q35, GOP, AHCI) 3-VM E2E + Verbose Boot ===", flush=True)
        disk_uefi = work / "uefi_ahci.img"
        m68_2.create_blank_disk(disk_uefi, 512 if args.expect_paragonshell else 256)
        ovmf_vars = work / "ovmf_vars_ahci.fd"
        shutil.copy2(ovmf_vars_src, ovmf_vars)

        uefi_inst_args = [
            "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars}",
            "-device", "ahci,id=ahci0",
            "-drive", f"file={disk_uefi},format=raw,if=none,id=hd0",
            "-device", "ide-hd,drive=hd0,bus=ahci0.0",
            "-drive", f"file={iso_path},format=raw,if=none,id=cd0,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ahci0.1,bootindex=1",
        ]
        log_b1 = drive_gui_installer_with_hotkey(
            uefi_inst_args, work, out_dir, "m68_4_uefi_ahci_install", grub_hotkey="i", do_cancel_only=False, timeout=args.timeout
        )
        (out_dir / "matrix_b_vm1_install.log").write_text(log_b1, encoding="utf-8")
        if "[VIDEO64] backend=uefi-gop" not in log_b1:
            raise RuntimeError("Matrix B VM1: missing [VIDEO64] backend=uefi-gop")
        m68_2.verify_gpt_and_fat(disk_uefi, work, "m68_4_uefi_ahci", check_fat=True)
        print("  [PASS] B1 (VM1): UEFI GOP GUI install + GPT sgdisk --verify + fsck.fat -n clean", flush=True)

        ovmf_vars_boot = work / "ovmf_vars_ahci_boot.fd"
        shutil.copy2(ovmf_vars_src, ovmf_vars_boot)
        uefi_boot_args = [
            "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-nic", "none",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars_boot}",
            "-device", "ahci,id=ahci0",
            "-drive", f"file={disk_uefi},format=raw,if=none,id=hd0",
            "-device", "ide-hd,drive=hd0,bus=ahci0.0,bootindex=1",
        ]
        if args.expect_paragonshell:
            log_b2 = run_installed_boot(
                uefi_boot_args,
                [
                    ("[PARAGONSHELL] READY STYLE=breeze", "@QMP:alt+f4"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_uefi_vm2_oobe",
                screendump_after_step=0,
                timeout=max(120.0, args.timeout),
            )
            (out_dir / "matrix_b_vm2_oobe.log").write_text(log_b2, encoding="utf-8")
            errs = check_markers(
                log_b2,
                [
                    "[CM64] Setup OobeComplete=0",
                    "[OOBE] STEP=4_NETWORK_FINISH net=offline",
                    "[OOBE] COMPLETE ",
                    "[PARAGONSHELL] READY STYLE=breeze",
                    "PLUGINS=10 SKIPPED_BAD=0",
                ],
                "Matrix B VM2 (Exact-ISO PARAGONSHELL)",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
            print("  [PASS] B2 (VM2, ISO detached, offline, zero side-loading): Offline OOBE -> PARAGONSHELL (Breeze, 10 widgets)", flush=True)

            log_b3 = run_installed_boot(
                uefi_boot_args,
                [
                    ("[FBCON] VERBOSE_BOOT_ACTIVE", ""),
                    ("[PARAGONSHELL] READY STYLE=breeze", "@QMP:alt+f4"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_uefi_vm3_verbose_reboot",
                grub_hotkey="s",
                screendump_after_step=0,
                timeout=max(120.0, args.timeout),
            )
            (out_dir / "matrix_b_vm3_verbose_reboot.log").write_text(log_b3, encoding="utf-8")
            errs = check_markers(
                log_b3,
                [
                    "[VIDEO64] backend=uefi-gop",
                    "[FBCON] VERBOSE_BOOT_ACTIVE",
                    "vram_readbacks=0",
                    "[CM64] Setup OobeComplete=1",
                    "[WINLOGON] OOBE_SKIPPED OobeComplete=1",
                    "[PARAGONSHELL] READY STYLE=breeze",
                    "PLUGINS=10 SKIPPED_BAD=0",
                ],
                "Matrix B VM3 (Exact-ISO PARAGONSHELL)",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
        else:
            log_b2 = run_installed_boot(
                uefi_boot_args,
                [
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "winlogon --host=PARAGON-UEFI --user=UEFIUSER --res=800x600 --tz=UTC"),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_uefi_vm2_oobe",
            )
            (out_dir / "matrix_b_vm2_oobe.log").write_text(log_b2, encoding="utf-8")
            errs = check_markers(
                log_b2,
                [
                    "[CM64] Setup OobeComplete=0",
                    "[OOBE] STEP=4_NETWORK_FINISH net=offline",
                    "[OOBE] COMPLETE user=UEFIUSER host=PARAGON-UEFI res=800x600 net=offline",
                    "[PARAGONDESK] READY workarea=800x560 boot_ok=1 res=800x600 user=UEFIUSER host=PARAGON-UEFI",
                ],
                "Matrix B VM2",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
            print("  [PASS] B2 (VM2, ISO detached, offline): Offline OOBE -> PRGNDESK READY", flush=True)

            log_b3 = run_installed_boot(
                uefi_boot_args,
                [
                    ("[FBCON] VERBOSE_BOOT_ACTIVE", ""),
                    ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                    ("apex64-krnl>", "shutdown"),
                ],
                work, out_dir, "m68_4_uefi_vm3_verbose_reboot",
                grub_hotkey="s",
                screendump_after_step=0,
            )
            (out_dir / "matrix_b_vm3_verbose_reboot.log").write_text(log_b3, encoding="utf-8")
            errs = check_markers(
                log_b3,
                [
                    "[VIDEO64] backend=uefi-gop",
                    "[FBCON] VERBOSE_BOOT_ACTIVE",
                    "vram_readbacks=0",
                    "[CM64] Setup OobeComplete=1",
                    "[WINLOGON] OOBE_SKIPPED OobeComplete=1",
                    "[PARAGONDESK] READY workarea=800x560 boot_ok=1 res=800x600 user=UEFIUSER host=PARAGON-UEFI",
                ],
                "Matrix B VM3",
            )
            if errs:
                raise RuntimeError("; ".join(errs))
        print("  [PASS] B3 (VM3, ISO detached): Installed GRUB Verbose Boot (/SOS) + OOBE skipped + PRGNDESK READY", flush=True)
        report["matrices"]["uefi_ahci_3vm"] = {"status": "PASS", "verbose_boot_verified": True}

        # =====================================================================
        # MATRIX B2: UEFI OVMF (q35, NVMe) Install + ISO-Detached Boot
        # =====================================================================
        print("\n=== Matrix B2: UEFI OVMF (q35, NVMe) Install + ISO-Detached Boot ===", flush=True)
        disk_nvme = work / "uefi_nvme.img"
        m68_2.create_blank_disk(disk_nvme, 512 if args.expect_paragonshell else 256)
        ovmf_vars_nvme = work / "ovmf_vars_nvme.fd"
        shutil.copy2(ovmf_vars_src, ovmf_vars_nvme)

        nvme_inst_args = [
            "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars_nvme}",
            "-drive", f"file={disk_nvme},format=raw,if=none,id=nv0",
            "-device", "nvme,drive=nv0,serial=PARAGONNVME",
            "-device", "ahci,id=ahci0",
            "-drive", f"file={iso_path},format=raw,if=none,id=cd0,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ahci0.0,bootindex=1",
        ]
        log_n1 = drive_gui_installer_with_hotkey(
            nvme_inst_args, work, out_dir, "m68_4_uefi_nvme_install", grub_hotkey="i", do_cancel_only=False, timeout=args.timeout
        )
        (out_dir / "matrix_b2_nvme_install.log").write_text(log_n1, encoding="utf-8")
        m68_2.verify_gpt_and_fat(disk_nvme, work, "m68_4_uefi_nvme", check_fat=True)

        ovmf_vars_nvme_boot = work / "ovmf_vars_nvme_boot.fd"
        shutil.copy2(ovmf_vars_src, ovmf_vars_nvme_boot)
        nvme_boot_args = [
            "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-nic", "none",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars_nvme_boot}",
            "-drive", f"file={disk_nvme},format=raw,if=none,id=nv0",
            "-device", "nvme,drive=nv0,serial=PARAGONNVME,bootindex=1",
        ]
        n2_cmds = (
            [
                ("[PARAGONSHELL] READY STYLE=breeze", "@QMP:alt+f4"),
                ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                ("apex64-krnl>", "shutdown"),
            ]
            if args.expect_paragonshell
            else [
                ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                ("apex64-krnl>", "shutdown"),
            ]
        )
        log_n2 = run_installed_boot(
            nvme_boot_args,
            n2_cmds,
            work, out_dir, "m68_4_uefi_nvme_boot",
            timeout=max(120.0, args.timeout),
        )
        (out_dir / "matrix_b2_nvme_boot.log").write_text(log_n2, encoding="utf-8")
        errs = check_markers(
            log_n2,
            ["[CM64] Setup OobeComplete=0", "[WINLOGON] SESSION_HANDOFF_OK"],
            "Matrix B2 NVMe",
        )
        if errs:
            raise RuntimeError("; ".join(errs))
        print("  [PASS] B2-NVMe: UEFI NVMe install + GPT/FAT32 clean + ISO-detached boot verified", flush=True)
        report["matrices"]["uefi_nvme_e2e"] = {"status": "PASS"}

        # =====================================================================
        # Post-qualification ISO immutability check
        # =====================================================================
        iso_sha_after = m68_2.sha256_file(iso_path)
        report["iso_sha256_after"] = iso_sha_after
        if iso_sha_after != iso_sha_before:
            raise RuntimeError(
                f"Immutable ISO SHA-256 changed! before={iso_sha_before} after={iso_sha_after}"
            )
        report["overall_pass"] = True
        (out_dir / "m68_4_e2e_report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(f"\n[M68_4_INSTALL_E2E] ALL PASS (BIOS 3-VM + UEFI AHCI 3-VM + UEFI NVMe + ISO immutable {iso_sha_after[:16]}...)", flush=True)
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
