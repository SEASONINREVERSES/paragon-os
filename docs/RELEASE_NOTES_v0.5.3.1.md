# Paragon OS v0.5.3.1 Release Notes (AMD64 Developer Preview)

**Release Date:** 2026-12-26  
**Milestones:** M68.1–M68.4 (Bootable Installer, Self-Install Engine, Ring 3 OOBE, Verbose Boot & Telemetry, Dual-Firmware 3-VM E2E Qualification)

## Highlights

- **M68.1 — Bootable Installer Media & Deterministic Payload Container (`36da76a`, PR #35):**
  - Added deterministic, bit-for-bit reproducible `PARAGON.PKG` (4 KiB-aligned payload archive) + `INSTALL.MAN` (canonical ASCII manifest with per-file FIPS 180-4 SHA-256 digests) builder (`tools/mkinstallpkg.py`).
  - Added `apex_mode=install` kernel boot mode with dual-firmware ISO9660 `D:\` mounting (`atapi0` on Legacy BIOS IDE ATAPI and `ahci_cd0` on UEFI `q35` AHCI SATAPI), read-only media guard, and manifest/SHA-256 verification.

- **M68.2 — Multi-Bus Self-Install Engine (`2c3f6e2`, PR #36):**
  - Implemented `base/ntos/ke/amd64/install64.c` supporting whole-disk clean installation across IDE ATA, SATA/AHCI, NVMe 1.4, and VirtIO-SCSI (`apex_blk`/`apex_vol`).
  - Automates MBR (Legacy BIOS) and CRC32-verified GPT + ESP + SYS (UEFI) partitioning, FAT32 formatting, streaming payload extraction from `D:\INSTALL\PARAGON.PKG` with per-file SHA-256 verification, GRUB bootloader installation (`i386-pc` MBR/core.img and `x86_64-efi` `BOOTX64.EFI`), and first-boot `SYSTEM.HIV` seeding (`OobeComplete=0`, `InstallVersion="0.5.3.1"`, `Shell=\APEX\PRGNDESK.EXE`).

- **M68.3 — 6-Page Graphical Installer & Ring 3 First-Boot OOBE (`29cec54`, PR #37):**
  - Implemented the 6-page graphical installer (`windows/core/gui_installer.c`) over BGA (`800x600`) and UEFI GOP with zero-write cancel before confirmation (`Esc` leaves blank disk SHA-256 unchanged), target disk selector, partition review, confirmation gate, progress view, and ACPI S5 shutdown.
  - Added Ring 3 **`OOBE.EXE`** (`apps/oobe/paragon_oobe.c`) launched automatically by `WINLOGON.EXE` when `OobeComplete=0`: 4-step local setup (Welcome, Hostname/User identity, Display resolution & Timezone, Online/Offline network check), atomic `SYSTEM.HIV` flush (`OobeComplete=1`), immediate auto-logon into `PRGNDESK.EXE`, and cold-reboot persistence.

- **M68.3b — Verbose Boot (`/SOS`), Kernel Telemetry Ring Buffer & `KLOG.EXE` (`62755a4`, PR #38):**
  - Added fixed-size, zero-heap-allocation 128 KiB Ring 0 kernel telemetry ring buffer (`base/ntos/ke/amd64/klog64.c`, `public/include/apex_klog.h`) with monotonic TSC/sequence stamps, subsystem/severity tags, and crash-tail export (16 KiB tail appended to `'MDMP'` dumps).
  - Added RAM-buffered Verbose Boot console (`windows/core/fbcon.c`, `apex_verbose=1`, zero VRAM readbacks), GRUB Entry 4 (`Paragon OS v0.5.3.1 (Verbose Boot / SOS)`), `\APEX\NTBTLOG.TXT` persistence with `\APEX\NTBTLOG.OLD` rotation (`klog-flush`), `NtQuerySystemInformation` class `SystemKernelLogInformation` (`NTDLL.DLL` export #12), and Ring 3 **`KLOG.EXE`** (`apps/klog/klog.c`).

- **M68.4 — Dual-Firmware 3-VM E2E Qualification & Hybrid RC Packaging (PR #39):**
  - Extended `tools/fetch_m44_grub.sh` to build both `i386-pc` and `x86_64-efi` targets from the verified unmodified upstream GNU GRUB `2.14` tarball, enabling bit-for-bit reproducible hybrid BIOS + UEFI El Torito release ISOs with embedded `/INSTALL/PARAGON.PKG` and `/INSTALL/INSTALL.MAN`.
  - Updated `tools/release_payload_manifest.json` (`m68-4-v1`) and `tools/build_release_bundle.py` to include `WINLOGON.EXE`, `PRGNDESK.EXE`, `OOBE.EXE`, `KLOG.EXE`, and `/INSTALL/{PARAGON.PKG,INSTALL.MAN}`.
  - Added `tools/m68_installer/run_m68_install_e2e.py`, `.github/workflows/m68-4-install-oobe-e2e.yml`, and the `m68-4-install-oobe-rc-qual` gate in `.github/workflows/release-candidate.yml` qualifying the exact immutable RC ISO across Legacy BIOS (IDE 3-VM E2E + zero-write cancel + `KLOG.EXE` + `NTBTLOG.TXT`), UEFI OVMF (AHCI 3-VM E2E + offline OOBE + Verbose Boot `/SOS`), and UEFI OVMF (NVMe install + ISO-detached boot).

## Verification & Invariants

- **Offline Digest-Pinned Reproducibility (WO 7):** Build 1 == Build 2 bit-for-bit across `apex_krnl64.elf`, hybrid BIOS+UEFI `apex-os-v0.5.3.1-amd64.iso`, `apex-os-v0.5.3.1-disk-template.img`, `.tar.gz`, and `.zip`.
- **Kernel & Security Invariants:** Zero `KeUserModeCallback()`, strict W^X & `EFER.NXE`, zero Ring 0 FP/SSE, zero heap allocations inside `klog64.c`, zero VRAM readbacks inside `fbcon.c`, zero disk writes in `apex_mode=diag` (M30 Boot 4), and 12 locked exports on `NTDLL.DLL` (783 total locked exports across 11 DLLs, preserving all 331 `v0.4.5` ordinals).
- **Out of Scope / Deferred to `v0.5.4+`:** Dual-boot OS detection, partition shrinking/resizing, `exFAT` (shelved), multi-user password login, online accounts, split-pane Qt `PRGNMON.EXE`, interactive Ring 0 `Ctrl+Alt+F1` console, and mobile/Termux hosts.
