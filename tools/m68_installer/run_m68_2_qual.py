#!/usr/bin/env python3
"""
Paragon OS Milestone 68.2 (WO-M68.2) — Multi-Bus Self-Contained Install Engine
Qualification Harness (Legacy BIOS MBR + UEFI OVMF GPT/ESP across ATA, AHCI,
NVMe, and VirtIO-SCSI).

Verifies all mandatory WO-M68.2 exit conditions:
  1. Zero-write cancel on blank disk (SHA-256 of all-zero image unchanged).
  2. Legacy BIOS MBR + GRUB 2.14 install onto IDE ATA (ata0) -> host fsck.fat -n
     0 errors -> ISO-detached cold boot into kernel with OobeComplete=0.
  3. UEFI OVMF GPT + 64 MiB ESP install onto SATA AHCI (ahci0) -> sgdisk --verify
     + fsck.fat -n (ESP & System) 0 errors -> ISO-detached UEFI cold boot mounting
     GPT Partition 2 with OobeComplete=0.
  4. UEFI OVMF GPT + 64 MiB ESP install onto NVMe (nvme0) -> sgdisk --verify
     0 errors -> ISO-detached UEFI cold boot mounting GPT Partition 2 with OobeComplete=0.
  5. UEFI OVMF GPT + 64 MiB ESP install onto VirtIO-SCSI (vscsi0) -> sgdisk --verify
     0 errors -> ISO-detached UEFI cold boot mounting GPT Partition 2 with OobeComplete=0.
"""

from __future__ import annotations

import hashlib
import os
import re
import select
import shutil
import struct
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


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def create_blank_disk(path: Path, size_mib: int = 256) -> None:
    with path.open("wb") as f:
        f.truncate(size_mib * 1024 * 1024)


def build_grub_bootloaders(work_dir: Path) -> tuple[Path, Path, Path]:
    """Build deterministic i386-pc core.img and x86_64-efi BOOTX64.EFI."""
    grub_prefix = Path("/usr")
    i386_dir = grub_prefix / "lib" / "grub" / "i386-pc"
    efi_dir = grub_prefix / "lib" / "grub" / "x86_64-efi"
    if not i386_dir.is_dir():
        raise RuntimeError(f"Missing GRUB i386-pc modules at {i386_dir}")
    if not efi_dir.is_dir():
        raise RuntimeError(f"Missing GRUB x86_64-efi modules at {efi_dir}")

    core_img = work_dir / "core.img"
    efi_img = work_dir / "BOOTX64.EFI"

    subprocess.run(
        [
            "grub-mkimage",
            "-d", str(i386_dir),
            "-O", "i386-pc",
            "-p", "(hd0,msdos1)/boot/grub",
            "-o", str(core_img),
            "biosdisk", "part_msdos", "fat", "multiboot", "multiboot2", "normal",
            "serial", "terminal", "echo", "test", "boot", "configfile", "all_video", "search", "search_fs_file",
        ],
        check=True,
    )
    subprocess.run(
        [
            "grub-mkimage",
            "-d", str(efi_dir),
            "-O", "x86_64-efi",
            "-p", "/EFI/BOOT",
            "-o", str(efi_img),
            "part_gpt", "part_msdos", "fat", "search", "search_fs_file",
            "multiboot2", "normal", "serial", "terminal", "echo", "test", "boot", "configfile", "all_video", "efi_gop",
        ],
        check=True,
    )
    return grub_prefix, core_img, efi_img


def build_install_iso(kernel_elf: Path, pkg_dir: Path, iso_out: Path, work_dir: Path) -> None:
    isodir = work_dir / "m68_2_iso"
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
        'menuentry "Install Paragon OS (M68.2 Qual)" {\n'
        '    if [ "$grub_platform" = "efi" ]; then\n'
        '        set gfxpayload=800x600x32\n'
        '        multiboot2 /boot/apex_krnl64.elf apex_mode=install\n'
        '    else\n'
        '        multiboot /boot/apex_krnl64.elf apex_mode=install\n'
        '    fi\n'
        '    boot\n'
        '}\n'
    )
    (isodir / "boot" / "grub" / "grub.cfg").write_text(grub_cfg, encoding="utf-8")
    subprocess.run(["grub-mkrescue", "-o", str(iso_out), str(isodir)], check=True)


def run_qemu_interactive(
    qemu_cmd: list[str],
    commands: list[tuple[str, str]],
    stop_marker: str,
    timeout_s: float = 120.0,
) -> str:
    """Run QEMU, send (wait_for, command_line) pairs over serial, and stop on stop_marker."""
    proc = subprocess.Popen(
        qemu_cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        bufsize=0,
    )
    buf = ""
    cmd_idx = 0
    deadline = time.monotonic() + timeout_s
    fd = proc.stdout.fileno()
    try:
        while time.monotonic() < deadline:
            if cmd_idx < len(commands):
                wait_for, cmd_str = commands[cmd_idx]
                if wait_for in buf:
                    if proc.stdin:
                        proc.stdin.write((cmd_str + "\n").encode("ascii"))
                        proc.stdin.flush()
                    cmd_idx += 1

            if stop_marker and cmd_idx >= len(commands):
                idx = buf.find(stop_marker)
                if idx != -1 and "\n" in buf[idx:]:
                    break

            rlist, _, _ = select.select([fd], [], [], 0.2)
            if rlist:
                chunk = os.read(fd, 4096)
                if not chunk:
                    break
                buf += chunk.decode("latin1", errors="replace")
            elif proc.poll() is not None:
                rem = os.read(fd, 65536)
                if rem:
                    buf += rem.decode("latin1", errors="replace")
                break
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
    return buf


def verify_fsck_fat_slice(disk_path: Path, start_lba: int, sector_count: int, work_dir: Path, tag: str) -> None:
    slice_img = work_dir / f"fsck_{tag}.img"
    with disk_path.open("rb") as src, slice_img.open("wb") as dst:
        src.seek(start_lba * 512)
        rem = sector_count * 512
        while rem > 0:
            chunk = src.read(min(rem, 4 * 1024 * 1024))
            if not chunk:
                break
            dst.write(chunk)
            rem -= len(chunk)
    res = subprocess.run(["fsck.fat", "-n", str(slice_img)], capture_output=True, text=True)
    slice_img.unlink(missing_ok=True)
    if res.returncode != 0:
        raise RuntimeError(f"fsck.fat -n failed on {tag}:\n{res.stdout}\n{res.stderr}")
    print(f"  [HOST_VERIFY] fsck.fat -n ({tag}): PASS (0 errors)")


def verify_gpt_and_fat(disk_path: Path, work_dir: Path, tag: str, check_fat: bool = True) -> None:
    res = subprocess.run(["sgdisk", "--verify", str(disk_path)], capture_output=True, text=True)
    if res.returncode != 0 or "No problems found" not in res.stdout:
        raise RuntimeError(f"sgdisk --verify failed on {tag}:\n{res.stdout}\n{res.stderr}")
    print(f"  [HOST_VERIFY] sgdisk --verify ({tag}): PASS (0 errors)")

    if not check_fat:
        return

    # Parse GPT entries at LBA 2 to extract ESP (P1) and System (P2)
    with disk_path.open("rb") as f:
        f.seek(2 * 512)
        entries = f.read(128 * 128)
    for idx in (0, 1):
        ent = entries[idx * 128 : (idx + 1) * 128]
        first_lba, last_lba = struct.unpack("<QQ", ent[32:48])
        if first_lba == 0 or last_lba <= first_lba:
            raise RuntimeError(f"Invalid GPT partition {idx + 1} on {tag}")
        verify_fsck_fat_slice(disk_path, first_lba, last_lba - first_lba + 1, work_dir, f"{tag}_p{idx + 1}")


def verify_mbr_and_fat(disk_path: Path, work_dir: Path, tag: str) -> None:
    with disk_path.open("rb") as f:
        mbr = f.read(512)
    if mbr[510] != 0x55 or mbr[511] != 0xAA:
        raise RuntimeError(f"Invalid MBR 0x55AA signature on {tag}")
    status, ptype = mbr[0x1BE], mbr[0x1BE + 4]
    start_lba, sec_cnt = struct.unpack("<II", mbr[0x1BE + 8 : 0x1BE + 16])
    if status != 0x80 or ptype != 0x0C or start_lba != 2048 or sec_cnt == 0:
        raise RuntimeError(f"Invalid MBR P1 on {tag}: status=0x{status:02x} type=0x{ptype:02x} lba={start_lba} cnt={sec_cnt}")
    print(f"  [HOST_VERIFY] MBR P1 active 0x0C start_lba={start_lba} sectors={sec_cnt}: PASS")
    verify_fsck_fat_slice(disk_path, start_lba, sec_cnt, work_dir, f"{tag}_mbr_p1")


def ovmf_args(ovmf: tuple[str, str, str | None], work_dir: Path, tag: str) -> list[str]:
    mode, code, vars_f = ovmf
    if mode == "pflash" and vars_f:
        vcopy = work_dir / f"ovmf_vars_{tag}.fd"
        shutil.copy2(vars_f, vcopy)
        return [
            "-drive", f"if=pflash,format=raw,readonly=on,file={code}",
            "-drive", f"if=pflash,format=raw,file={vcopy}",
        ]
    return ["-bios", code]


def assert_boot_oobe_zero(log: str, label: str, expect_rootvol_bus: str | None = None) -> None:
    if "[CM64] Setup OobeComplete=0 InstallVersion=0.5.4.2 Shell=\\APEX\\PARAGONSHELL.EXE" not in log:
        print(log[-3000:])
        raise RuntimeError(f"[{label}] Missing [CM64] Setup OobeComplete=0 marker on ISO-detached cold boot")
    if expect_rootvol_bus:
        pat = rf"\[ROOTVOL64\]\s+Mounted C:\\\s+dev=\S+\s+bus={re.escape(expect_rootvol_bus)}\s+scheme=GPT\s+part=2"
        if not re.search(pat, log):
            print(log[-3000:])
            raise RuntimeError(f"[{label}] Missing GPT Partition 2 root-volume marker for bus={expect_rootvol_bus}")
    print(f"  [COLD_BOOT] {label}: PASS (ISO-detached cold boot, OobeComplete=0, Shell=\\APEX\\PARAGONSHELL.EXE)")


def main() -> int:
    kernel_elf = BUILD_DIR / "apex_krnl64.elf"
    if not kernel_elf.is_file():
        print(f"FAIL: missing {kernel_elf}; build amd64 kernel first", file=sys.stderr)
        return 1

    ovmf = find_ovmf()
    if not ovmf:
        print("FAIL: OVMF firmware not found", file=sys.stderr)
        return 1

    with tempfile.TemporaryDirectory(prefix="m68_2_qual_") as td:
        work = Path(td)
        grub_prefix, core_img, efi_img = build_grub_bootloaders(work)

        pkg_dir = work / "pkg"
        subprocess.run(
            [
                sys.executable,
                str(REPO_ROOT / "tools" / "mkinstallpkg.py"),
                "--build-dir", str(BUILD_DIR),
                "--out-dir", str(pkg_dir),
                "--grub-prefix", str(grub_prefix),
                "--grub-core-img", str(core_img),
                "--efi-bootx64", str(efi_img),
                "--version", "0.5.4.2",
            ],
            check=True,
        )

        iso_path = work / "paragon_m68_2_installer.iso"
        build_install_iso(kernel_elf, pkg_dir, iso_path, work)
        print(f"[M68_2_QUAL] Built installer ISO: {iso_path.stat().st_size} bytes")

        # ------------------------------------------------------------------
        # Scenario 1: Zero-Write Cancel on blank 256 MiB IDE ATA disk
        # ------------------------------------------------------------------
        print("\n=== Scenario 1: Zero-Write Cancel (Legacy BIOS pc, ata0) ===")
        disk_cancel = work / "disk_cancel.img"
        create_blank_disk(disk_cancel, 256)
        sha_before = sha256_file(disk_cancel)
        cmd_cancel = [
            "qemu-system-x86_64", "-machine", "pc", "-m", "512M",
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"file={disk_cancel},format=raw,if=ide,index=0,media=disk",
            "-drive", f"file={iso_path},format=raw,if=ide,index=2,media=cdrom",
            "-boot", "d",
        ]
        log_cancel = run_qemu_interactive(
            cmd_cancel,
            [("apex64-krnl>", "m68_install ata0 bios cancel")],
            "[M68_2_INSTALL]",
            timeout_s=60.0,
        )
        sha_after = sha256_file(disk_cancel)
        if "outcome=FAILED_PRE_WRITE" not in log_cancel or "modified=0" not in log_cancel or sha_before != sha_after:
            print(log_cancel[-2500:])
            raise RuntimeError("Scenario 1 FAIL: zero-write cancel modified target disk or wrong outcome")
        print(f"  [PASS] Zero-write cancel: FAILED_PRE_WRITE, modified=0, SHA-256 unchanged ({sha_after[:16]}...)")

        # ------------------------------------------------------------------
        # Scenario 2: Legacy BIOS MBR Install on IDE ATA (ata0) + Cold Boot
        # ------------------------------------------------------------------
        print("\n=== Scenario 2: Legacy BIOS MBR Install (pc, ata0) + ISO-Detached Cold Boot ===")
        disk_ata = work / "disk_ata.img"
        create_blank_disk(disk_ata, 256)
        cmd_ata_inst = [
            "qemu-system-x86_64", "-machine", "pc", "-m", "512M",
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"file={disk_ata},format=raw,if=ide,index=0,media=disk",
            "-drive", f"file={iso_path},format=raw,if=ide,index=2,media=cdrom",
            "-boot", "d",
        ]
        log_ata = run_qemu_interactive(
            cmd_ata_inst,
            [("apex64-krnl>", "m68_install ata0 bios")],
            "[M68_2_INSTALL]",
            timeout_s=150.0,
        )
        if "outcome=SUCCESS" not in log_ata or "uefi=0" not in log_ata or "reg=1" not in log_ata:
            print(log_ata[-3000:])
            raise RuntimeError("Scenario 2 FAIL: BIOS MBR install on ata0 failed")
        print("  [INSTALL] BIOS MBR install on ata0: PASS")
        verify_mbr_and_fat(disk_ata, work, "ata0")

        cmd_ata_boot = [
            "qemu-system-x86_64", "-machine", "pc", "-m", "512M",
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"file={disk_ata},format=raw,if=ide,index=0,media=disk",
            "-boot", "c",
        ]
        log_ata_boot = run_qemu_interactive(
            cmd_ata_boot, [], "[RELEASE64] SERIAL_FALLBACK_READY", timeout_s=90.0
        )
        assert_boot_oobe_zero(log_ata_boot, "BIOS ata0")

        # ------------------------------------------------------------------
        # Scenario 3: UEFI OVMF GPT+ESP Install on SATA AHCI (ahci0) + Cold Boot
        # ------------------------------------------------------------------
        print("\n=== Scenario 3: UEFI OVMF GPT+ESP Install (q35, ahci0) + ISO-Detached Cold Boot ===")
        disk_ahci = work / "disk_ahci.img"
        create_blank_disk(disk_ahci, 256)
        cmd_ahci_inst = [
            "qemu-system-x86_64", "-machine", "q35", "-m", "512M",
            *ovmf_args(ovmf, work, "ahci_inst"),
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"id=hd0,file={disk_ahci},format=raw,if=none",
            "-device", "ide-hd,drive=hd0,bus=ide.0",
            "-drive", f"id=cd0,file={iso_path},format=raw,if=none,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ide.1,bootindex=1",
        ]
        log_ahci = run_qemu_interactive(
            cmd_ahci_inst,
            [("apex64-krnl>", "m68_install ahci0 uefi")],
            "[M68_2_INSTALL]",
            timeout_s=150.0,
        )
        if "outcome=SUCCESS" not in log_ahci or "uefi=1" not in log_ahci or "reg=1" not in log_ahci:
            print(log_ahci[-3000:])
            raise RuntimeError("Scenario 3 FAIL: UEFI GPT install on ahci0 failed")
        print("  [INSTALL] UEFI GPT+ESP install on ahci0: PASS")
        verify_gpt_and_fat(disk_ahci, work, "ahci0", check_fat=True)

        cmd_ahci_boot = [
            "qemu-system-x86_64", "-machine", "q35", "-m", "512M",
            *ovmf_args(ovmf, work, "ahci_boot"),
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"id=hd0,file={disk_ahci},format=raw,if=none",
            "-device", "ide-hd,drive=hd0,bus=ide.0,bootindex=1",
        ]
        log_ahci_boot = run_qemu_interactive(
            cmd_ahci_boot, [], "[RELEASE64] SERIAL_FALLBACK_READY", timeout_s=90.0
        )
        assert_boot_oobe_zero(log_ahci_boot, "UEFI ahci0", expect_rootvol_bus="AHCI")

        # ------------------------------------------------------------------
        # Scenario 4: UEFI OVMF GPT+ESP Install on NVMe (nvme0) + Cold Boot
        # ------------------------------------------------------------------
        print("\n=== Scenario 4: UEFI OVMF GPT+ESP Install (q35, nvme0) + ISO-Detached Cold Boot ===")
        disk_nvme = work / "disk_nvme.img"
        create_blank_disk(disk_nvme, 256)
        cmd_nvme_inst = [
            "qemu-system-x86_64", "-machine", "q35", "-m", "512M",
            *ovmf_args(ovmf, work, "nvme_inst"),
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"id=nv0,file={disk_nvme},format=raw,if=none",
            "-device", "nvme,drive=nv0,serial=PARAGONNVME0",
            "-drive", f"id=cd0,file={iso_path},format=raw,if=none,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ide.0,bootindex=1",
        ]
        log_nvme = run_qemu_interactive(
            cmd_nvme_inst,
            [("apex64-krnl>", "m68_install nvme0 uefi")],
            "[M68_2_INSTALL]",
            timeout_s=150.0,
        )
        if "outcome=SUCCESS" not in log_nvme or "uefi=1" not in log_nvme or "reg=1" not in log_nvme:
            print(log_nvme[-3000:])
            raise RuntimeError("Scenario 4 FAIL: UEFI GPT install on nvme0 failed")
        print("  [INSTALL] UEFI GPT+ESP install on nvme0: PASS")
        verify_gpt_and_fat(disk_nvme, work, "nvme0", check_fat=False)

        cmd_nvme_boot = [
            "qemu-system-x86_64", "-machine", "q35", "-m", "512M",
            *ovmf_args(ovmf, work, "nvme_boot"),
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-drive", f"id=nv0,file={disk_nvme},format=raw,if=none",
            "-device", "nvme,drive=nv0,serial=PARAGONNVME0,bootindex=1",
        ]
        log_nvme_boot = run_qemu_interactive(
            cmd_nvme_boot, [], "[RELEASE64] SERIAL_FALLBACK_READY", timeout_s=90.0
        )
        assert_boot_oobe_zero(log_nvme_boot, "UEFI nvme0", expect_rootvol_bus="NVMe")

        # ------------------------------------------------------------------
        # Scenario 5: UEFI OVMF GPT+ESP Install on VirtIO-SCSI (vscsi0) + Cold Boot
        # ------------------------------------------------------------------
        print("\n=== Scenario 5: UEFI OVMF GPT+ESP Install (q35, vscsi0) + ISO-Detached Cold Boot ===")
        disk_vscsi = work / "disk_vscsi.img"
        create_blank_disk(disk_vscsi, 256)
        cmd_vscsi_inst = [
            "qemu-system-x86_64", "-machine", "q35", "-m", "512M",
            *ovmf_args(ovmf, work, "vscsi_inst"),
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-device", "virtio-scsi-pci,id=scsi0",
            "-drive", f"id=vs0,file={disk_vscsi},format=raw,if=none",
            "-device", "scsi-hd,drive=vs0,bus=scsi0.0",
            "-drive", f"id=cd0,file={iso_path},format=raw,if=none,readonly=on",
            "-device", "ide-cd,drive=cd0,bus=ide.0,bootindex=1",
        ]
        log_vscsi = run_qemu_interactive(
            cmd_vscsi_inst,
            [("apex64-krnl>", "m68_install vscsi0 uefi")],
            "[M68_2_INSTALL]",
            timeout_s=150.0,
        )
        if "outcome=SUCCESS" not in log_vscsi or "uefi=1" not in log_vscsi or "reg=1" not in log_vscsi:
            print(log_vscsi[-3000:])
            raise RuntimeError("Scenario 5 FAIL: UEFI GPT install on vscsi0 failed")
        print("  [INSTALL] UEFI GPT+ESP install on vscsi0: PASS")
        verify_gpt_and_fat(disk_vscsi, work, "vscsi0", check_fat=False)

        cmd_vscsi_boot = [
            "qemu-system-x86_64", "-machine", "q35", "-m", "512M",
            *ovmf_args(ovmf, work, "vscsi_boot"),
            "-display", "none", "-serial", "stdio", "-no-reboot",
            "-device", "virtio-scsi-pci,id=scsi0",
            "-drive", f"id=vs0,file={disk_vscsi},format=raw,if=none",
            "-device", "scsi-hd,drive=vs0,bus=scsi0.0,bootindex=1",
        ]
        log_vscsi_boot = run_qemu_interactive(
            cmd_vscsi_boot, [], "[RELEASE64] SERIAL_FALLBACK_READY", timeout_s=90.0
        )
        assert_boot_oobe_zero(log_vscsi_boot, "UEFI vscsi0", expect_rootvol_bus="VirtIO-SCSI")

    print("\n[M68_2_QUAL] ALL 5 SCENARIOS PASSED (Cancel + BIOS ata0 + UEFI ahci0/nvme0/vscsi0)!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
