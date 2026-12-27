#!/usr/bin/env python3
"""
Paragon OS v0.5.3.1 (Rev 4) — Live QEMU Qualification for Verbose Boot (/SOS),
klog64 Ring Buffer, KLOG.EXE, NTBTLOG.TXT Rotation, and 16 KiB 'MDMP' Crash Tail.
"""
from __future__ import annotations

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools" / "m68_installer"))
import run_m68_2_qual as m68_2  # type: ignore


def build_verbose_iso(kernel_elf: Path, out_iso: Path, extra_args: str) -> None:
    iso_root = out_iso.parent / f"iso_root_{out_iso.stem}"
    if iso_root.exists():
        shutil.rmtree(iso_root)
    (iso_root / "boot" / "grub").mkdir(parents=True, exist_ok=True)
    shutil.copy2(kernel_elf, iso_root / "boot" / "apex_krnl64.elf")

    grub_cfg = f"""\
serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1
terminal_input console serial
terminal_output console serial
insmod all_video

set timeout=0
set default=0

menuentry "Paragon OS Rev4 Qualification" {{
    if [ "$grub_platform" = "efi" ]; then
        set gfxpayload=800x600x32
        multiboot2 /boot/apex_krnl64.elf {extra_args}
    else
        multiboot /boot/apex_krnl64.elf {extra_args}
    fi
    boot
}}
"""
    (iso_root / "boot" / "grub" / "grub.cfg").write_text(grub_cfg, encoding="utf-8")
    subprocess.run(
        ["grub-mkrescue", "-o", str(out_iso), str(iso_root)],
        check=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )


def wait_for_marker(log_path: Path, marker: str, timeout: float, start_pos: int = 0) -> int:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if log_path.is_file():
            data = log_path.read_text(encoding="utf-8", errors="replace")
            idx = data.find(marker, start_pos)
            if idx != -1:
                return idx + len(marker)
        time.sleep(0.15)
    tail = log_path.read_text(encoding="utf-8", errors="replace")[-1600:] if log_path.is_file() else ""
    raise AssertionError(f"Timed out waiting for {marker!r} (from offset {start_pos}). Log tail:\n{tail}")


def qmp_screendump(qmp_sock: Path, ppm_path: Path) -> None:
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(5.0)
    s.connect(str(qmp_sock))
    s.recv(4096)
    s.sendall(b'{"execute":"qmp_capabilities"}\n')
    s.recv(4096)
    cmd = json.dumps({"execute": "screendump", "arguments": {"filename": str(ppm_path)}}) + "\n"
    s.sendall(cmd.encode("utf-8"))
    s.recv(4096)
    s.close()


def send_cmd(proc: subprocess.Popen, cmd: str) -> None:
    assert proc.stdin is not None
    proc.stdin.write((cmd + "\n").encode("utf-8"))
    proc.stdin.flush()


def main() -> int:
    build_dir = REPO_ROOT / "build" / "amd64"
    kernel_elf = build_dir / "apex_krnl64.elf"
    base_disk = build_dir / "apex_disk64.img"
    assert kernel_elf.is_file(), f"Missing {kernel_elf}"
    assert base_disk.is_file(), f"Missing {base_disk}"

    out_dir = REPO_ROOT / "build" / "m68_3b_qual"
    out_dir.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="m68_3b_") as td:
        tdp = Path(td)
        iso_verbose = tdp / "verbose_diag.iso"
        build_verbose_iso(kernel_elf, iso_verbose, "apex_mode=diag apex_verbose=1")

        work_disk = tdp / "work_disk.img"
        shutil.copy2(base_disk, work_disk)

        # --- Pass 1: BIOS pc + apex_verbose=1 + KLOG.EXE + NTBTLOG.TXT rotation + MDMP ---
        log_bios = out_dir / "bios_verbose_klog.log"
        qmp_sock = tdp / "qmp_bios.sock"
        ppm_bios = out_dir / "bios_verbose_fbcon.ppm"

        cmd = [
            "qemu-system-x86_64",
            "-machine", "pc",
            "-m", "256M",
            "-vga", "std",
            "-display", "none",
            "-no-reboot",
            "-cdrom", str(iso_verbose),
            "-drive", f"file={work_disk},format=raw,if=ide,index=0,media=disk",
            "-boot", "d",
            "-serial", "stdio",
            "-qmp", f"unix:{qmp_sock},server,nowait",
        ]

        with open(log_bios, "wb") as lf:
            proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=lf, stderr=subprocess.STDOUT)
            try:
                cur = wait_for_marker(log_bios, "[FBCON] VERBOSE_BOOT_ACTIVE", 35.0, 0)
                cur = wait_for_marker(log_bios, "apex64-krnl>", 25.0, cur)

                # Capture QMP screenshot of verbose boot fbcon
                qmp_screendump(qmp_sock, ppm_bios)
                assert ppm_bios.is_file() and ppm_bios.stat().st_size > 100000, "BIOS fbcon screenshot missing/empty"

                # Test Ring 3 KLOG.EXE --boot
                send_cmd(proc, "klog-exec --boot")
                cur = wait_for_marker(log_bios, "[KLOG] DONE", 20.0, cur)

                # Test Ring 3 KLOG.EXE -f --tag MM64,BOOT64 --stats 100 --max-iters 2
                send_cmd(proc, "klog-exec -f --tag MM64,BOOT64 --stats 100 --max-iters 2")
                cur = wait_for_marker(log_bios, "[KLOG_STATS]", 20.0, cur)
                cur = wait_for_marker(log_bios, "[KLOG] DONE", 20.0, cur)

                # Test fbcon replay command
                send_cmd(proc, "fbcon-replay")
                cur = wait_for_marker(log_bios, "[FBCON] REPLAY_OK", 15.0, cur)

                # Test NTBTLOG.TXT flush + NTBTLOG.OLD rotation (2 flushes)
                send_cmd(proc, "klog-flush")
                cur = wait_for_marker(log_bios, "[KLOG64] NTBTLOG_FLUSH ok=1", 15.0, cur)
                send_cmd(proc, "klog-flush")
                cur = wait_for_marker(log_bios, "[KLOG64] NTBTLOG_FLUSH ok=1", 15.0, cur)

                # Test M68 selftest (including 16 KiB MDMP crash tail)
                send_cmd(proc, "m68-selftest")
                cur = wait_for_marker(log_bios, "[M68_KERNEL_SELFTEST] PASS", 15.0, cur)

                send_cmd(proc, "halt")
                time.sleep(0.5)
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()

        bios_text = log_bios.read_text(encoding="utf-8", errors="replace")
        for req in (
            "[FBCON] VERBOSE_BOOT_ACTIVE",
            "vram_readbacks=0",
            "[BOOT64]",
            "[MM64]",
            "[KLOG_STATS]",
            "[POOL_TAG]",
            "[KLOG] DONE",
            "[FBCON] REPLAY_OK",
            "[KLOG64] NTBTLOG_FLUSH ok=1",
            "[M68_KERNEL_SELFTEST] PASS",
        ):
            assert req in bios_text, f"BIOS verbose log missing {req!r}"

        # Verify NTBTLOG.TXT and NTBTLOG.OLD exist on FAT32 disk image via mtools
        import struct
        hdr = work_disk.read_bytes()[:512]
        fat_off = 0
        if hdr[82:87] != b"FAT32" and hdr[510:512] == b"\x55\xaa":
            p1_lba = struct.unpack_from("<I", hdr, 446 + 8)[0]
            if p1_lba > 0:
                fat_off = p1_lba * 512
        img_spec = f"{work_disk}@@{fat_off}" if fat_off else str(work_disk)
        m_env = os.environ.copy()
        m_env["MTOOLS_SKIP_CHECK"] = "1"
        mdir = subprocess.run(
            ["mdir", "-i", img_spec, "::/APEX"],
            capture_output=True, text=True, check=True, env=m_env,
        ).stdout
        assert "NTBTLOG  TXT" in mdir or "NTBTLOG.TXT" in mdir, f"NTBTLOG.TXT missing in ::/APEX:\n{mdir}"
        assert "NTBTLOG  OLD" in mdir or "NTBTLOG.OLD" in mdir, f"NTBTLOG.OLD missing in ::/APEX:\n{mdir}"
        btlog = subprocess.run(
            ["mtype", "-i", img_spec, "::/APEX/NTBTLOG.TXT"],
            capture_output=True, text=True, check=True, env=m_env,
        ).stdout
        assert "Paragon OS Boot Log" in btlog and "[BOOT64]" in btlog, "NTBTLOG.TXT content incomplete"
        print(f"[M68_3B_BIOS] PASS (fbcon screenshot={ppm_bios.stat().st_size}B, NTBTLOG.TXT={len(btlog)}B, rotated to NTBTLOG.OLD)", flush=True)

        # --- Pass 2: UEFI OVMF q35 + apex_verbose=1 ---
        ovmf_mode, ovmf_code, ovmf_vars_tmpl = m68_2.find_ovmf()
        ovmf_vars = tdp / "OVMF_VARS.fd"
        shutil.copy2(ovmf_vars_tmpl, ovmf_vars)
        log_uefi = out_dir / "uefi_verbose_klog.log"
        qmp_uefi = tdp / "qmp_uefi.sock"
        ppm_uefi = out_dir / "uefi_verbose_fbcon.ppm"

        ucmd = [
            "qemu-system-x86_64",
            "-machine", "q35",
            "-m", "256M",
            "-vga", "std",
            "-display", "none",
            "-no-reboot",
            "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            "-drive", f"if=pflash,format=raw,file={ovmf_vars}",
            "-cdrom", str(iso_verbose),
            "-boot", "d",
            "-serial", "stdio",
            "-qmp", f"unix:{qmp_uefi},server,nowait",
        ]
        with open(log_uefi, "wb") as lf:
            proc = subprocess.Popen(ucmd, stdin=subprocess.PIPE, stdout=lf, stderr=subprocess.STDOUT)
            try:
                cur = wait_for_marker(log_uefi, "[FBCON] VERBOSE_BOOT_ACTIVE", 45.0, 0)
                cur = wait_for_marker(log_uefi, "apex64-krnl>", 25.0, cur)
                qmp_screendump(qmp_uefi, ppm_uefi)
                assert ppm_uefi.is_file() and ppm_uefi.stat().st_size > 100000, "UEFI fbcon screenshot missing/empty"
                send_cmd(proc, "halt")
                time.sleep(0.5)
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()

        uefi_text = log_uefi.read_text(encoding="utf-8", errors="replace")
        assert "[VIDEO64] backend=uefi-gop" in uefi_text, "UEFI pass did not boot with UEFI GOP"
        assert "[FBCON] VERBOSE_BOOT_ACTIVE" in uefi_text and "vram_readbacks=0" in uefi_text
        print(f"[M68_3B_UEFI] PASS (UEFI GOP fbcon screenshot={ppm_uefi.stat().st_size}B, vram_readbacks=0)", flush=True)

    print("[M68_3B_KLOG_QUAL] ALL PASS", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
