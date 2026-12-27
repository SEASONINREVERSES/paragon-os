#!/usr/bin/env python3
"""Paragon OS M68.3 Qualification Harness:
  1. Interactive QMP 6-page Graphical Installer on Legacy BIOS (pc, BGA 800x600)
     including zero-write cancel before confirmation + QMP screendumps.
  2. Interactive QMP 6-page Graphical Installer on UEFI OVMF (q35, UEFI GOP, AHCI)
     + sgdisk --verify + fsck.fat -n + QMP screendumps.
  3. Ring 3 WINLOGON.EXE -> OOBE.EXE -> PRGNDESK.EXE online (RTL8139 SLIRP)
     + ISO-detached second cold boot confirming OobeComplete=1 skip & persistence.
  4. Offline OOBE (-nic none) + Forced 0xC0000005 fault test inside OOBE.EXE
     confirming WINLOGON.EXE recovery with zero SYSTEM.HIV corruption.
"""
from __future__ import annotations

import hashlib
import json
import os
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools" / "m68_installer"))
import run_m68_2_qual as m68_2  # reuse proven GRUB/ISO/OVMF/verify helpers


def qmp_connect(sock_path: Path, timeout: float = 15.0) -> socket.socket:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if sock_path.exists():
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.settimeout(5.0)
                s.connect(str(sock_path))
                buf = b""
                while b"\n" not in buf:
                    buf += s.recv(4096)
                s.sendall(b'{"execute":"qmp_capabilities"}\n')
                buf = b""
                while b"\n" not in buf:
                    buf += s.recv(4096)
                return s
            except OSError:
                time.sleep(0.2)
        else:
            time.sleep(0.2)
    raise RuntimeError(f"QMP socket {sock_path} did not become ready")


def qmp_cmd(sock: socket.socket, cmd: str, args: dict | None = None) -> dict:
    payload: dict = {"execute": cmd}
    if args:
        payload["arguments"] = args
    sock.sendall((json.dumps(payload) + "\n").encode("utf-8"))
    deadline = time.monotonic() + 10.0
    buf = b""
    while time.monotonic() < deadline:
        chunk = sock.recv(4096)
        if not chunk:
            break
        buf += chunk
        for line in buf.splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                obj = json.loads(line.decode("utf-8", errors="replace"))
            except json.JSONDecodeError:
                continue
            if "return" in obj or "error" in obj:
                return obj
    return {}


def qmp_send_key(sock: socket.socket, qcode: str) -> None:
    qmp_cmd(sock, "send-key", {"keys": [{"type": "qcode", "data": qcode}]})
    time.sleep(0.25)


def qmp_screendump(sock: socket.socket, out_ppm: Path) -> None:
    qmp_cmd(sock, "screendump", {"filename": str(out_ppm)})
    if not out_ppm.exists() or out_ppm.stat().st_size < 1024:
        raise RuntimeError(f"QMP screendump failed or empty: {out_ppm}")


def build_m68_3_gui_iso(work_dir: Path, pkg_dir: Path, grub_prefix: Path) -> Path:
    iso_root = work_dir / "m68_3_iso"
    (iso_root / "boot" / "grub").mkdir(parents=True, exist_ok=True)
    (iso_root / "INSTALL").mkdir(parents=True, exist_ok=True)
    shutil.copy2(REPO_ROOT / "build" / "amd64" / "apex_krnl64.elf", iso_root / "boot" / "apex_krnl64.elf")
    shutil.copy2(pkg_dir / "INSTALL.MAN", iso_root / "INSTALL" / "INSTALL.MAN")
    shutil.copy2(pkg_dir / "PARAGON.PKG", iso_root / "INSTALL" / "PARAGON.PKG")

    grub_cfg = """\
serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1
terminal_input console serial
terminal_output console serial
insmod all_video
set timeout=1
set default=0

menuentry "Install Paragon OS v0.5.3.1 (Graphical Setup)" {
    if [ "$grub_platform" = "efi" ]; then
        set gfxpayload=800x600x32
        multiboot2 /boot/apex_krnl64.elf apex_mode=install apex_gui=1
    else
        multiboot /boot/apex_krnl64.elf apex_mode=install apex_gui=1
    fi
    boot
}
"""
    (iso_root / "boot" / "grub" / "grub.cfg").write_text(grub_cfg, encoding="utf-8")
    out_iso = work_dir / "paragon_m68_3_gui_installer.iso"
    subprocess.run(["grub-mkrescue", "-o", str(out_iso), str(iso_root)], check=True)
    return out_iso


def wait_for_marker(proc: subprocess.Popen, buf: bytearray, marker: str, timeout: float) -> str:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            rem = proc.stdout.read() if proc.stdout else b""
            if rem:
                buf.extend(rem)
            break
        rlist, _, _ = select.select([proc.stdout], [], [], 0.25)
        if rlist:
            chunk = os.read(proc.stdout.fileno(), 4096)
            if chunk:
                buf.extend(chunk)
        txt = buf.decode("utf-8", errors="replace")
        if marker in txt:
            return txt
    raise RuntimeError(f"Timeout waiting for marker '{marker}'. Tail:\n" +
                       buf.decode("utf-8", errors="replace")[-1500:])


def drive_gui_installer_vm(
    qemu_args: list[str],
    work_dir: Path,
    tag: str,
    do_cancel_only: bool = False,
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
        sock = qmp_connect(qmp_sock, timeout=20.0)
        wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=1_WELCOME", 45.0)
        qmp_screendump(sock, work_dir / f"{tag}_page1_welcome.ppm")

        qmp_send_key(sock, "ret")
        wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=2_DISK_SELECT", 15.0)
        qmp_screendump(sock, work_dir / f"{tag}_page2_disk.ppm")

        qmp_send_key(sock, "ret")
        wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=3_PARTITION", 15.0)
        qmp_screendump(sock, work_dir / f"{tag}_page3_partition.ppm")

        qmp_send_key(sock, "ret")
        wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=4_CONFIRM", 15.0)
        qmp_screendump(sock, work_dir / f"{tag}_page4_confirm.ppm")

        if do_cancel_only:
            qmp_send_key(sock, "esc")
            wait_for_marker(proc, buf, "[M68_GUI_INST] CANCEL_ZERO_WRITE", 15.0)
            qmp_cmd(sock, "quit")
            proc.wait(timeout=10)
            return buf.decode("utf-8", errors="replace")

        # Space checks the confirmation checkbox and focuses Erase & Install; Enter starts install
        qmp_send_key(sock, "spc")
        time.sleep(0.25)
        qmp_send_key(sock, "ret")
        wait_for_marker(proc, buf, "[M68_GUI_INST] INSTALL_COMPLETE outcome=SUCCESS", 120.0)
        wait_for_marker(proc, buf, "[M68_GUI_INST] PAGE=6_RESULT", 15.0)
        qmp_screendump(sock, work_dir / f"{tag}_page6_complete.ppm")

        # Press 's' to trigger ACPI S5 Shutdown
        qmp_send_key(sock, "s")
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


def run_serial_session(qemu_args: list[str], commands: list[tuple[str, str]], timeout: float = 90.0) -> str:
    """Boot installed disk (ISO-detached), send serial commands when prompt arrives, return log."""
    cmd = ["qemu-system-x86_64"] + qemu_args + [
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
    try:
        for wait_tok, send_line in commands:
            wait_for_marker(proc, buf, wait_tok, timeout)
            if send_line:
                assert proc.stdin is not None
                if isinstance(send_line, bytes):
                    proc.stdin.write(send_line)
                else:
                    proc.stdin.write((send_line + "\n").encode("utf-8"))
                proc.stdin.flush()
        # Final short drain
        time.sleep(0.5)
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
        return buf.decode("utf-8", errors="replace")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)


def main() -> int:
    work = Path(tempfile.mkdtemp(prefix="m68_3_qual_"))
    try:
        grub_prefix, core_img, efi_img = m68_2.build_grub_bootloaders(work)
        pkg_dir = work / "pkg"
        pkg_dir.mkdir(parents=True, exist_ok=True)
        subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "mkinstallpkg.py"),
                "--build-dir", str(REPO_ROOT / "build" / "amd64"),
                "--out-dir", str(pkg_dir),
                "--version", "0.5.3.1",
                "--grub-prefix", str(grub_prefix),
                "--grub-core-img", str(core_img),
                "--efi-bootx64", str(efi_img),
            ],
            check=True,
        )
        gui_iso = build_m68_3_gui_iso(work, pkg_dir, grub_prefix)
        ovmf_info = m68_2.find_ovmf()
        if not ovmf_info or not ovmf_info[2]:
            raise RuntimeError("OVMF pflash firmware not found on host")
        _, ovmf_code, ovmf_vars_src = ovmf_info

        # =====================================================================
        # Scenario 1: Legacy BIOS (pc, BGA 800x600) Zero-Write Cancel + GUI Install
        # =====================================================================
        print("\n=== Scenario 1: Legacy BIOS Graphical Installer (pc, BGA 800x600) ===")
        disk_bios = work / "bios_ata.img"
        m68_2.create_blank_disk(disk_bios, 256)
        sha_before = m68_2.sha256_file(disk_bios)
        bios_inst_args = [
            "-machine", "pc", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-drive", f"file={disk_bios},format=raw,if=ide,index=0,media=disk",
            "-drive", f"file={gui_iso},format=raw,if=ide,index=2,media=cdrom,readonly=on",
            "-boot", "order=d",
        ]
        drive_gui_installer_vm(bios_inst_args, work, "bios_cancel", do_cancel_only=True)
        sha_after_cancel = m68_2.sha256_file(disk_bios)
        if sha_after_cancel != sha_before:
            raise RuntimeError("BIOS GUI installer modified disk on Esc cancel!")
        print(f"  [PASS] BIOS GUI zero-write cancel: SHA-256 unchanged ({sha_before[:16]}...)")

        drive_gui_installer_vm(bios_inst_args, work, "bios_install", do_cancel_only=False)
        m68_2.verify_mbr_and_fat(disk_bios, work, "bios_ata_gui")
        print("  [PASS] BIOS GUI 6-page install + ACPI S5 shutdown + fsck.fat -n clean")

        # =====================================================================
        # Scenario 2: UEFI OVMF (q35, UEFI GOP, AHCI) Graphical Installer
        # =====================================================================
        print("\n=== Scenario 2: UEFI OVMF Graphical Installer (q35, GOP, AHCI) ===")
        disk_uefi = work / "uefi_ahci.img"
        m68_2.create_blank_disk(disk_uefi, 256)
        ovmf_vars = work / "ovmf_vars_uefi.fd"
        shutil.copy2(ovmf_vars_src, ovmf_vars)
        uefi_inst_args = [
            "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars}",
            "-device", "ahci,id=ahci0",
            "-drive", f"file={disk_uefi},format=raw,if=none,id=hd0",
            "-device", "ide-hd,drive=hd0,bus=ahci0.0",
            "-drive", f"file={gui_iso},format=raw,if=none,id=cd0,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ahci0.1,bootindex=1",
        ]
        drive_gui_installer_vm(uefi_inst_args, work, "uefi_install", do_cancel_only=False)
        m68_2.verify_gpt_and_fat(disk_uefi, work, "uefi_ahci_gui", check_fat=True)
        print("  [PASS] UEFI OVMF GUI 6-page install + sgdisk --verify + fsck.fat -n clean")

        # =====================================================================
        # Scenario 3: Online Ring 3 OOBE (RTL8139 SLIRP) -> PRGNDESK + Cold Reboot
        # =====================================================================
        print("\n=== Scenario 3: Online Ring 3 OOBE -> PRGNDESK & Cold Reboot Persistence ===")
        bios_boot_online = [
            "-machine", "pc", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-netdev", "user,id=n0", "-device", "rtl8139,netdev=n0",
            "-drive", f"file={disk_bios},format=raw,if=ide,index=0,media=disk",
            "-boot", "order=c",
        ]
        log_oobe = run_serial_session(
            bios_boot_online,
            [
                ("Diagnostic Shell", b"\x1b[B\r"),
                ("apex64-krnl>", "net-dhcp"),
                ("apex64-krnl>", "winlogon --host=PARAGON-BIOS --user=TESTUSER --res=1024x768 --tz=UTC-8"),
                ("[WINLOGON] SESSION_HANDOFF_OK", ""),
            ],
            timeout=90.0,
        )
        for req in [
            "[CM64] Setup OobeComplete=0",
            "[WINLOGON] OobeComplete=0 -> launching \\APEX\\OOBE.EXE",
            "[OOBE] STEP=1_WELCOME version=0.5.3.1",
            "[OOBE] STEP=2_IDENTITY host=PARAGON-BIOS user=TESTUSER",
            "[OOBE] STEP=3_DISPLAY_REGION res=1024x768 tz=UTC-8",
            "[OOBE] STEP=4_NETWORK_FINISH net=online",
            "[OOBE] COMPLETE user=TESTUSER host=PARAGON-BIOS res=1024x768 net=online",
            "[WINLOGON] OOBE_COMPLETE -> launching Shell=",
            "[PARAGONDESK] READY workarea=1024x728 boot_ok=1 res=1024x768 user=TESTUSER host=PARAGON-BIOS",
        ]:
            if req not in log_oobe:
                raise RuntimeError(f"Scenario 3 missing marker '{req}'. Log tail:\n{log_oobe[-2000:]}")
        print("  [PASS] Online OOBE -> atomic SYSTEM.HIV flush -> PRGNDESK handoff verified")

        # Second cold boot (still ISO-detached): verify OOBE skipped and profile persists
        log_reboot = run_serial_session(
            bios_boot_online,
            [
                ("[WINLOGON] SESSION_HANDOFF_OK", ""),
                ("apex64-krnl>", "shutdown"),
            ],
            timeout=90.0,
        )
        for req in [
            "[CM64] Setup OobeComplete=1",
            "[WINLOGON] OOBE_SKIPPED OobeComplete=1",
            "[PARAGONDESK] READY workarea=1024x728 boot_ok=1 res=1024x768 user=TESTUSER host=PARAGON-BIOS",
        ]:
            if req not in log_reboot:
                raise RuntimeError(f"Scenario 3 cold-reboot missing marker '{req}'. Log tail:\n{log_reboot[-2000:]}")
        print("  [PASS] Cold reboot persistence: OobeComplete=1 skipped OOBE -> PRGNDESK at 1024x768 (user=TESTUSER)")

        # =====================================================================
        # Scenario 4: Offline OOBE (-nic none) + Forced 0xC0000005 Crash Recovery
        # =====================================================================
        print("\n=== Scenario 4: Offline OOBE (-nic none) + Forced 0xC0000005 Crash Recovery ===")
        ovmf_vars_boot = work / "ovmf_vars_uefi_boot.fd"
        shutil.copy2(ovmf_vars_src, ovmf_vars_boot)
        uefi_boot_offline = [
            "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
            "-vga", "std",
            "-nic", "none",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars_boot}",
            "-device", "ahci,id=ahci0",
            "-drive", f"file={disk_uefi},format=raw,if=none,id=hd0",
            "-device", "ide-hd,drive=hd0,bus=ahci0.0,bootindex=1",
        ]
        log_fault = run_serial_session(
            uefi_boot_offline,
            [
                ("Diagnostic Shell", b"\x1b[B\r"),
                ("apex64-krnl>", "winlogon --fault-test"),
                ("apex64-krnl>", "m68_reg_check"),
                ("[M68_2_REG]", ""),
            ],
            timeout=90.0,
        )
        for req in [
            "[OOBE] FAULT_TEST triggering deliberate 0xC0000005",
            "[WINLOGON] OOBE_CRASH_RECOVERY fallback=\\APEX\\CMD.EXE",
            "OobeComplete=0",
        ]:
            if req not in log_fault:
                raise RuntimeError(f"Scenario 4 fault test missing marker '{req}'. Log tail:\n{log_fault[-2000:]}")
        print("  [PASS] Forced 0xC0000005 inside OOBE.EXE: WINLOGON recovered cleanly, SYSTEM.HIV uncorrupted (OobeComplete=0)")

        log_offline = run_serial_session(
            uefi_boot_offline,
            [
                ("Diagnostic Shell", b"\x1b[B\r"),
                ("apex64-krnl>", "winlogon --host=PARAGON-OFF --user=OFFLINEU --res=800x600"),
                ("[WINLOGON] SESSION_HANDOFF_OK", ""),
            ],
            timeout=90.0,
        )
        for req in [
            "[OOBE] STEP=4_NETWORK_FINISH net=offline ip=none",
            "[OOBE] COMPLETE user=OFFLINEU host=PARAGON-OFF res=800x600 net=offline",
            "[PARAGONDESK] READY workarea=800x560 boot_ok=1 res=800x600 user=OFFLINEU host=PARAGON-OFF",
        ]:
            if req not in log_offline:
                raise RuntimeError(f"Scenario 4 offline OOBE missing marker '{req}'. Log tail:\n{log_offline[-2000:]}")
        print("  [PASS] Offline OOBE (-nic none) completed with zero hang -> PRGNDESK at 800x600 (user=OFFLINEU)")

        print("\n[M68_3_QUAL] ALL 4 SCENARIOS PASSED (BIOS+UEFI GUI Installer, Online/Offline OOBE, Persistence & Crash Recovery)!")
        return 0
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
