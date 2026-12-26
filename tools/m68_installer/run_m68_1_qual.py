#!/usr/bin/env python3
"""
Paragon OS Milestone 68.1 — Bootable Installer Media Dual-Firmware Qualification.

Verifies all WO-M68.1 exit conditions:
  1. tools/mkinstallpkg.py clean double-build determinism (Build 1 == Build 2).
  2. Dual BIOS + UEFI bootable ISO containing \INSTALL\PARAGON.PKG + \INSTALL\INSTALL.MAN.
  3. Live QEMU Legacy BIOS (-machine pc -cdrom) boot into APEX_BOOT_INSTALL
     (apex_mode=install), mounting D:\ via IDE ATAPI (atapi0), verifying
     PARAGON.PKG integrity in guest, and enforcing INSTALL_MEDIA + RO guard.
  4. Live QEMU UEFI OVMF (-machine q35 + SATA AHCI CD-ROM) boot into
     APEX_BOOT_INSTALL (apex_mode=install), mounting D:\ via AHCI SATAPI (ahci_cd0),
     verifying PARAGON.PKG integrity in guest, and enforcing INSTALL_MEDIA + RO guard.
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
BUILD_DIR = REPO_ROOT / "build" / "amd64"


def find_ovmf() -> tuple[str, str, str | None] | None:
    pairs = [
        ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
        ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
        ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
    ]
    for code, vars_f in pairs:
        if os.path.isfile(code) and os.path.isfile(vars_f):
            return ("pflash", code, vars_f)
    for single in ("/usr/share/ovmf/OVMF.fd", "/usr/share/OVMF/OVMF.fd"):
        if os.path.isfile(single):
            return ("bios", single, None)
    return None


def build_install_iso(kernel_elf: Path, pkg_dir: Path, iso_out: Path, work_dir: Path) -> None:
    isodir = work_dir / "m68_1_iso"
    (isodir / "boot" / "grub").mkdir(parents=True, exist_ok=True)
    (isodir / "INSTALL").mkdir(parents=True, exist_ok=True)
    shutil.copy2(kernel_elf, isodir / "boot" / "apex_krnl64.elf")
    shutil.copy2(pkg_dir / "PARAGON.PKG", isodir / "INSTALL" / "PARAGON.PKG")
    shutil.copy2(pkg_dir / "INSTALL.MAN", isodir / "INSTALL" / "INSTALL.MAN")

    grub_cfg = (
        'serial --unit=0 --speed=115200 --word=8 --parity=no --stop=1\n'
        'terminal_input console serial\n'
        'terminal_output console serial\n'
        'insmod all_video\n'
        'set timeout=0\n'
        'set default=0\n'
        'menuentry "Install Paragon OS (M68.1 Qual)" {\n'
        '    if [ "$grub_platform" = "efi" ]; then\n'
        '        set gfxpayload=800x600x32\n'
        '        multiboot2 /boot/apex_krnl64.elf apex_mode=install apex_install_verify=1\n'
        '    else\n'
        '        multiboot /boot/apex_krnl64.elf apex_mode=install apex_install_verify=1\n'
        '    fi\n'
        '    boot\n'
        '}\n'
    )
    (isodir / "boot" / "grub" / "grub.cfg").write_text(grub_cfg, encoding="utf-8")
    subprocess.run(["grub-mkrescue", "-o", str(iso_out), str(isodir)], check=True)


def run_qemu_and_capture(qemu_cmd: list[str], timeout_s: float = 60.0) -> str:
    proc = subprocess.Popen(
        qemu_cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        bufsize=0,
    )
    buf: list[str] = []
    deadline = time.monotonic() + timeout_s
    try:
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                rem = proc.stdout.read()
                if rem:
                    buf.append(rem.decode("latin1", errors="replace"))
                break
            line = proc.stdout.readline()
            if not line:
                time.sleep(0.05)
                continue
            txt = line.decode("latin1", errors="replace")
            buf.append(txt)
            joined = "".join(buf)
            if "[INSTALL64] INSTALLER_BOOT_READY" in joined or "apex64-krnl>" in joined:
                break
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
    return "".join(buf)


def verify_log(log: str, expect_fw: str, expect_dev: str, expect_bus: str) -> list[str]:
    errs: list[str] = []
    pat_media = (
        rf"\[M68_1_INSTALL_MEDIA\]\s+MODE=install\s+firmware={expect_fw}\s+"
        rf"mounted=1\s+dev={expect_dev}\s+bus={expect_bus}\s+install_media=1\s+ro_guard=PASS"
    )
    if not re.search(pat_media, log):
        errs.append(f"Missing media marker matching: {pat_media}")
    if not re.search(r"\[M68_1_INSTALL_MEDIA\]\s+MANIFEST_OK\s+entries=\d+\s+pkg_bytes=\d+\s+verified=\d+\s+status=PASS", log):
        errs.append("Missing MANIFEST_OK status=PASS marker")
    if "[M68_1_INSTALL_MEDIA] VERIFY_COMPLETE" not in log:
        errs.append("Missing VERIFY_COMPLETE marker")
    if "[INSTALL64] INSTALLER_BOOT_READY" not in log:
        errs.append("Missing INSTALLER_BOOT_READY marker")
    return errs


def self_test() -> int:
    bios_ok = (
        "[M68_1_INSTALL_MEDIA] MODE=install firmware=bios mounted=1 dev=atapi0 bus=ATAPI install_media=1 ro_guard=PASS\n"
        "[M68_1_INSTALL_MEDIA] MANIFEST_OK entries=5 pkg_bytes=24576 verified=5 status=PASS\n"
        "[M68_1_INSTALL_MEDIA] VERIFY_COMPLETE\n"
        "[INSTALL64] INSTALLER_BOOT_READY version=0.5.3\n"
    )
    uefi_ok = (
        "[M68_1_INSTALL_MEDIA] MODE=install firmware=uefi mounted=1 dev=ahci_cd0 bus=AHCI install_media=1 ro_guard=PASS\n"
        "[M68_1_INSTALL_MEDIA] MANIFEST_OK entries=5 pkg_bytes=24576 verified=5 status=PASS\n"
        "[M68_1_INSTALL_MEDIA] VERIFY_COMPLETE\n"
        "[INSTALL64] INSTALLER_BOOT_READY version=0.5.3\n"
    )
    assert verify_log(bios_ok, "bios", "atapi0", "ATAPI") == []
    assert verify_log(uefi_ok, "uefi", "ahci_cd0", "AHCI") == []
    assert len(verify_log(bios_ok.replace("ro_guard=PASS", "ro_guard=FAIL"), "bios", "atapi0", "ATAPI")) == 1
    print("[M68_1_QUAL] self-test PASS")
    return 0


def main() -> int:
    if "--self-test" in sys.argv:
        return self_test()

    # 1. Double-build determinism check
    subprocess.run([sys.executable, str(REPO_ROOT / "tools" / "mkinstallpkg.py"), "--self-test"], check=True)

    kernel_elf = BUILD_DIR / "apex_krnl64.elf"
    if not kernel_elf.is_file():
        print(f"ERROR: missing kernel {kernel_elf}", file=sys.stderr)
        return 1

    ovmf = find_ovmf()
    if ovmf is None:
        print("ERROR: OVMF UEFI firmware not found", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="paragon_m68_1_qual_") as td:
        work = Path(td)
        pkg_dir = work / "pkg"
        subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "mkinstallpkg.py"),
                "--repo-root", str(REPO_ROOT),
                "--build-dir", str(BUILD_DIR),
                "--out-dir", str(pkg_dir),
            ],
            check=True,
        )

        iso_path = work / "paragon_m68_1_install.iso"
        build_install_iso(kernel_elf, pkg_dir, iso_path, work)

        # Create a blank 16 MiB target disk (proves installer boots cleanly with blank disk)
        blank_disk = work / "blank_target.img"
        with blank_disk.open("wb") as fp:
            fp.truncate(16 * 1024 * 1024)

        # 2. Legacy BIOS (-machine pc -cdrom) qualification
        print("[M68_1_QUAL] Booting Legacy BIOS (-machine pc -cdrom)...", flush=True)
        bios_cmd = [
            "qemu-system-x86_64",
            "-machine", "pc",
            "-cpu", "qemu64",
            "-m", "256M",
            "-display", "none",
            "-serial", "stdio",
            "-monitor", "none",
            "-no-reboot",
            "-drive", f"file={blank_disk},format=raw,if=ide,index=0,media=disk",
            "-cdrom", str(iso_path),
            "-boot", "d",
        ]
        bios_log = run_qemu_and_capture(bios_cmd, timeout_s=60.0)
        bios_errs = verify_log(bios_log, "bios", "atapi0", "ATAPI")
        if bios_errs:
            print("=== BIOS SERIAL LOG ===\n" + bios_log)
            for e in bios_errs:
                print(f"[M68_1_QUAL] BIOS FAIL: {e}", file=sys.stderr)
            return 1
        print("[M68_1_QUAL] Legacy BIOS (-machine pc, atapi0) PASS", flush=True)

        # 3. UEFI OVMF (-machine q35 + SATA AHCI CD-ROM) qualification
        print("[M68_1_QUAL] Booting UEFI OVMF (-machine q35, AHCI SATAPI CD-ROM)...", flush=True)
        uefi_cmd = [
            "qemu-system-x86_64",
            "-machine", "q35",
            "-cpu", "qemu64",
            "-m", "256M",
            "-display", "none",
            "-serial", "stdio",
            "-monitor", "none",
            "-no-reboot",
            "-drive", f"id=cd0,file={iso_path},format=raw,if=none,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ide.0,bootindex=1",
            "-drive", f"id=hd0,file={blank_disk},format=raw,if=none",
            "-device", "ide-hd,drive=hd0,bus=ide.1,bootindex=2",
        ]
        if ovmf[0] == "pflash":
            vars_copy = work / "OVMF_VARS.fd"
            shutil.copy2(ovmf[2], vars_copy)
            uefi_cmd += [
                "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf[1]}",
                "-drive", f"if=pflash,format=raw,file={vars_copy}",
            ]
        else:
            uefi_cmd += ["-bios", ovmf[1]]

        uefi_log = run_qemu_and_capture(uefi_cmd, timeout_s=75.0)
        uefi_errs = verify_log(uefi_log, "uefi", "ahci_cd0", "AHCI")
        if uefi_errs:
            print("=== UEFI SERIAL LOG ===\n" + uefi_log)
            for e in uefi_errs:
                print(f"[M68_1_QUAL] UEFI FAIL: {e}", file=sys.stderr)
            return 1
        print("[M68_1_QUAL] UEFI OVMF (-machine q35, ahci_cd0) PASS", flush=True)

    print("[M68_1_QUAL] PASS (BIOS atapi0 + UEFI q35 ahci_cd0 + mkinstallpkg Build1==Build2 verified)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
