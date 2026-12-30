# Paragon OS Component Maturity Matrix (`v0.5.4.2`)

This document summarizes the **current (`v0.5.4.2`)**, **qualified on `main`**, **planned (`v0.5.5`–`v0.5.7` / `v0.5.8`–`v0.6.0`)**, and **deferred/out-of-scope** status of **Paragon OS** (AMD64). For operating instructions and system requirements, see [`docs/PARAGON_OS_MANUAL.md`](PARAGON_OS_MANUAL.md).

## Status Boundary (`v0.5.4.2` on `main`)

| Stage | Current State |
| :--- | :--- |
| **Current (`v0.5.4.2` / `main`)** | **`M69`–`M74.3` (`9296abc`, PR #49, 43/43 PR CI green):** Builds on the `v0.5.4.1` integrated ISO with **WO-M74.3** live-boot `PARAGONSHELL.EXE` routing, **512 MiB** default launcher RAM, 5-second GRUB UX, frameless shell geometry + `WS_EX_TOPMOST` Z-order, interactive PS/2 mouse/cursor pipeline, and `Alt+F4` clean exit (`Esc` guarded). | Full integrated **51.0 MiB** bootable installer ISO (`apex-os-v0.5.4.1-amd64.iso`) and **512 MiB** disk template (`apex-os-v0.5.4.1-disk-template.img`, 384 verified `INSTALL.MAN`/`PARAGON.PKG` entries totaling 41.8 MiB) + GPL/LGPL corresponding-source tarballs (`m48-wine-10.0-corresponding-source.tar.gz`, `m70-breeze-5.27.11-corresponding-source.tar.gz`). Ships **`PARAGONSHELL.EXE`** (multi-panel Qt 5.15.2 + isolated `breeze.dll` shell, 4 layout presets, 10 `IParagonWidget` DLLs), **`PARAGONSET.EXE`** (6-tab appearance & wallpaper settings + sandboxed `.zip`/`.tar.gz`/`.tar.xz` offline theme importer), **`PRGNMON.EXE`** (split-pane kernel telemetry terminal + `Ctrl+Alt+F12` hang-dump), **`paragon-deco`** 32-bpp ARGB window chrome + ARGB `HCURSOR` + `Shell_NotifyIconA/W`, **M74 2D Compositing Perf** (Ring 0 64-bit integer SWAR compositor + `'Sw74'` dirty-rect coalescer, 1.96× BGA / 3.19× virtio-gpu 2D speedup; Ring 3 SSE2 + DPI-tiered atlas cache), and zero-side-loading 3-VM BIOS IDE + UEFI AHCI + UEFI NVMe E2E proof. |
| **Earlier Published Releases** | **`v0.5.4.1`** (`22dba4b`, frozen; first integrated 51.0 MiB ISO), **`v0.5.4`** (`97da42c`, frozen), **`v0.5.3.1`** (`15503c0`, `M68.1`–`M68.4` dual-firmware installer, OOBE & `/SOS` `KLOG.EXE`), **`v0.5.3`** (`832d217`, `M65`–`M68` NT Fundamentals Overhaul), **`v0.5.2`** (`01343cc`, `M61`–`M64` Storage/AHCI/NVMe/UEFI GPT), **`v0.5.1.1`** (`769126c`), **`v0.5.1`** (`c448910`), **`v0.5.0`**, **`v0.4.5`**, **`v0.4.1`**, **`v0.4.0`**, and frozen **`i386-freeze-v0.2.38c`** (`42b154e`, mirrored in `SEASONINREVERSES/paragon-os-i386`). |
| **Planned (`v0.5.5`–`v0.5.7`)** | **`v0.5.5` (`M75`–`M77`):** Isolated `kvantum.dll` SVG `QStylePlugin` + `.kvconfig` importer (`M75`), window snapping + auto-hide/dodge docks + `NIF_INFO` toasts + 96/120/144 DPI scaling (`M76`), Intel HDA (`intel_hda.c`) + `w_audio.dll` (`M77`). **`v0.5.6` (`M78`–`M82`):** `PRGNFILES.EXE` + `ShellExecuteExW` file associations (`M78`), `PRGNEDIT.EXE`/`PRGNVIEW.EXE`/`PRGNTERM.EXE` (`M79`), `virtio-net-pci` + Mozilla `cacert.pem` (`M80`), 1 GiB release media headroom (`M81`). **`v0.5.7` (`M83`–`M87`):** **Paragon Browser** (UXP/Goanna Win64 413-symbol compatibility bridge & 2D bring-up). |
| **Downstream Horizon (`v0.5.8` / `v0.6.0`)** | Software OpenGL (`v0.5.8`: Mesa Gallium `softpipe` -> `llvmpipe`); hardware-accelerated 3D (`v0.6.0`: strictly **x86_64 Linux + KVM** hosts via `virtio-gpu-gl` Venus+Zink / VirGL); `ext3` journaling; full-duplex audio; PE32-on-AMD64 (`WoW64`) apps. |
| **Permanently Out of Scope** | **exFAT** (shelved/removed at `d17fef7`), Universal Top Menu, Live KDE Store, Aurorae, KWin, X11, Wayland, D-Bus, systemd, SDDM, KWallet, Linux `.so` plugins, `Qt5Qml`/`Qt5Quick`/`Kirigami`, Ring 0 POSIX PTY, Chromium/Blink, Android / Termux / WHPX 3D hosts, 32-bit `.sys` drivers, Linux driver shims, unverified bare-metal hardware guarantees. |

## 1. Architecture & Build Coverage

| Component | amd64 (Active Sole Target) | i386 (Deprecated / Frozen at `v0.2.38c`) | Verification |
| :--- | :--- | :--- | :--- |
| Dual Legacy BIOS (Multiboot v1) + 64-bit UEFI (Multiboot2 + GOP + ACPI RSDP) | Verified (`M60`–`M74.1`) | Verified on frozen tag (`PAE+NX`, `PAE-no-NX`, `no-PAE` halt); manual dispatch | `qemu-system-x86_64` (`-machine pc` & `-machine q35` OVMF) on every push/PR |
| Independent installed ISO-detached boot (GNU GRUB `2.14` `i386-pc` & `x86_64-efi`) | Verified (`M68.4` & `WO-M74.1` 3-VM BIOS IDE, UEFI AHCI & UEFI NVMe) | N/A | `run_m68_install_e2e.py` (`sgdisk`, `fsck.fat -n`, zero side-loading) |
| Freestanding GCC + MinGW-w64 kernel & PE builds (GNU Make `4.3+`) | Verified (`RELEASE` + `RELAY=1`; `elf_phys_end=0x00BD27E4 < 16 MiB`) | Build-only smoke (`make ARCH=i386` Option 2) | `41` CI workflows (`43` PR checks), Nightly, RC WO 7 offline double-build |
| `512 MiB` integrated FAT32 disk image (writable VFAT LFN) & `SYSTEM.HIV` | Verified (`384` `INSTALL.MAN`/`PARAGON.PKG` entries, 41.8 MiB) | Verified (`7` keys, `20` values, `1,452 B`) | `tools/mkinstallpkg.py`, `tools/build_release_bundle.py`, `fsck.fat -n` |
| TJF journaled FS (USA fixup, torn-write, ARIES WAL) | Verified (`3/3`) | Verified on frozen tag (`3/3`) | `host_tjfutil` + guest `[TJF]` PASS |
| Security Reference Monitor (DACL/SACL/Deny precedence) | Verified (`4/4`) | Verified on frozen tag (`4/4`) | Guest `[SE]` PASS |

## 2. Memory Management, Executive & Protection (`M65`–`M74.1`)

| Capability | amd64 (Active Sole Target) | i386 (Deprecated / Frozen) | Notes |
| :--- | :--- | :--- | :--- |
| Strict W^X image loading & hardware NX (`EFER.NXE`) | Verified | Verified on frozen tag | Zero `RWE` `LOAD` segments; zero Ring 0 FP/SSE instructions (`objdump -d` audited); `ke_cb=0` |
| Per-process VAD tree, 4-state PFN & Commit Charge (`M65`) | Verified (`m65-mm-vad-heap-sections.yml`) | Deprecated | 64 KiB null-guard, demand-zero commit, `Free`/`Zeroed`/`Active`/`Standby` PFN, `mm-stats` |
| Guard-page stacks, slab Process Heap, Sections & Pool Tags (`M65`) | Verified | Deprecated | `STATUS_STACK_OVERFLOW` guard pages, multi-segment `Heap*`/`MSVCRT`, `CreateFileMapping`/`MapViewOfFile` (shared + COW), 4-byte ASCII `pool-tags`, 8 KiB worker TEBs (`TlsSlots[64]`) |
| Executive concurrency, IOCP, WDM & Verifier (`M66`) | Verified (`m66-exec-sync-hygiene.yml`) | Deprecated | Ring 3 spin `CRITICAL_SECTION`, `ERESOURCE` lock hierarchy, IOCP (`OVERLAPPED` bit-0 bypass), WDM PDO→FDO, RDTSC cycle accounting, opt-in Kernel Verifier, `exec-stats`/`locks`/`m66-selftest` |
| User-pointer `APEX_TRY` + `ProbeForRead`/`Write` & Lucovsky SEH (`M68`) | Verified (`m68-shell-decouple-rc.yml`) | Frozen | Standardized `ERROR_INVALID_PARAMETER (87)` vs `ERROR_NOACCESS (998)`; 1st/2nd-chance SEH filter-before-unwind + `AbnormalTermination()` |
| Ring 3 fault isolation (`0xC0000005`), OOP Crash Capture & WO 6 recovery | Verified (BGA + `virtio-gpu` 2D + `M73`) | Frozen | Out-of-process `'MDMP'` 128 KiB crash capture + 16 KiB `klog64` tail, `0` leaked pool/PFN/handles, `WINLOGON.EXE` 2× respawn + 3× `CMD.EXE` fallback |

## 3. Core PE Loader, UX Desktop, Storage, Networking & CI (`M1`–`M74.1`)

| Area / Milestone | Primary Files | Status & Verification |
| :--- | :--- | :--- |
| Upstream Reuse Controls, Packaging & Two-Tier CI (`M31`, `M45`, `M60.5`, `WO-M74.1`) | `third_party/UPSTREAM_MANIFEST.json`, `tools/verify_m31_reuse_controls.py`, `tools/release_payload_manifest.json` (`m74-1-v054-1-v1`), `tools/build_release_bundle.py`, `.github/workflows/*.yml` | **Verified** (`41` workflows / `43` PR checks; fail-closed `--require-integrated` WO 7 double-build; corresponding-source tarballs; full integrated ISO builds locked to RC gates only). |
| Shared `lib/apex_ldr/ldr.c` & PE32 (`base/ntos/mm/pe.c`) | `lib/apex_ldr/ldr.c`, `base/ntos/mm/pe.c`, `tools/host_{ldrtest,ldrfuzz,pe32test}.c` | **Verified** (64-bit ASan+UBSan + `-m32` host fuzzers `20,000` ops; `O(1)` export hint-index + `.local` probing; `\APEX\` before `\APEX\QT5\` non-Qt priority; fixed-base refusal). |
| Display & 2D SWAR Compositor (`M46`, `M54`, `M60`, `M69`, `M74`) | `drivers/video/{virtio_gpu,gop_fb,bga_fb}.c`, `windows/core/{win32k,m67_win32k,paragon_deco}.c`, `public/include/apex_m74_swar.h`, `lib/paragon_theme/atlas_cache.cpp` | **Verified** (`800×600`, `1024×768`, `1280×720` 32-bpp; `paragon-deco` ARGB window chrome + ARGB `HCURSOR`; Ring 0 64-bit SWAR + `'Sw74'` dirty-rect coalescer giving 1.96× BGA / 3.19× virtio-gpu 2D speedup; Ring 3 SSE2 + <=8 MiB DPI-tiered atlas cache). |
| Integrated Runtime: Qt `5.15.2`, `Qt5Svg`, `breeze.dll`, Wine `10.0` & Tier 2 (`M47`–`M51`, `M70`, `WO-M74.1`) | `\APEX\QT5\`, `tools/m48_wine_pe64/`, `tools/m49_pe_qt/`, `tools/m70_breeze/` | **Verified** (512 MiB integrated FAT32 disk & 51.0 MiB ISO; ICU-free Qt `5.15.2` + `Qt5Svg.dll` + `qwindows.dll`, isolated `styles/breeze.dll` + curated `breeze-icons`, Wine `10.0` `SHLWAPI.DLL`/`VERSION.DLL`, `15` MIT Tier 2 DLLs). |
| Modular UX Desktop, Settings & Telemetry (`M69`–`M73`) | `apps/paragonshell/`, `apps/paragonset/`, `apps/prgnmon/`, `lib/paragon_theme/` | **Verified** (`PARAGONSHELL.EXE` with 4 presets + 10 `IParagonWidget` DLLs, `PARAGONSET.EXE` 6-tab settings + 3 MIT SVG wallpapers + sandboxed `.zip`/`.tar.gz`/`.tar.xz` theme importer, `PRGNMON.EXE` telemetry terminal + `Ctrl+Alt+F12` hang-dump, OOBE Desktop Style Picker, `apps.json`, global hotkeys). |
| Bootable Installer, OOBE & Verbose `/SOS` (`M68.1`–`M68.4`) | `base/setup/{install_engine_m68,gui_installer}.c`, `apps/oobe/paragon_oobe.c`, `apps/klog/klog.c`, `base/ntos/ke/klog64.c` | **Verified** (Dual BIOS+UEFI 3-VM zero-side-loading clean install across IDE, AHCI & NVMe; 6-page GUI setup with zero-write cancel; `OOBE.EXE`; `/SOS` `fbcon.c` + `KLOG.EXE` + `\APEX\NTBTLOG.TXT`). |
| Win NT PE64 Debugging & Writable VFAT LFN (`M52`) | `tools/apex_deps.py`, `drivers/fs/fat32.c`, `base/ntos/ke/amd64/arch64.c` | **Verified** (`[DBG_LOAD]`, `[ODS]`, `[STUB_HIT]`, `.pdata` `[DBG_CRASH]`/`[DBG_FRAME]`, orphan-free read/write VFAT LFN `fsck.fat -n` clean). |
| Live SLIRP Internet Networking (`M53`, `M66`) | `net/tcpip/`, `subsystems/win32/{ws2_32,iphlpapi}/` | **Verified** (RTL8139 `0x10EC:0x8139`, DHCPv4, ARP, RFC 1035 DNS, TCP/UDP over SLIRP, `WS2_32.DLL`/`IPHLPAPI.DLL`, socket `ReadFile`/`WriteFile` + timeouts). |
| USB xHCI 1.1 HID/MSC & Win32 Clipboard (`M54`) | `drivers/usb/xhci.c`, `windows/core/win32k.c` | **Verified** (PCI `qemu-xhci`, USB keyboard/mouse, USB BOT/SCSI FAT32 LFN & `ext2`, kernel-backed `CF_TEXT`/`CF_UNICODETEXT` clipboard). |
| Core Native Apps, Crypto & CLI (`M55`–`M58`) | `apps/{explorer,taskmgr,browser,cmd}/`, `subsystems/win32/{shell32,bcrypt,crypt32,ntdll,advapi32}/` | **Verified** (`APEXEXP.EXE`, `APEXTMGR.EXE`, `APEXWEB.EXE` + UXP staging, Ring 3 `CMD.EXE`, ChaCha20 CSPRNG + FIPS 180-4 SHA-256). |
| Unified Storage: `apex_blk`, AHCI, NVMe, VirtIO-SCSI, ATAPI, `DISKPART.EXE` (`M59`, `M61`–`M64`) | `drivers/storage/{apex_blk,ahci,nvme,scsi_core,virtio_scsi,ata_pio,atapi}.c`, `apps/diskpart/diskpart.c` | **Verified** (SATA/AHCI 1.3.1, NVMe 1.4 + ACPI `MCFG`/PCIe ECAM/MSI-X + hardened 50M CQ poll, VirtIO-SCSI 1.0+, ATAPI ISO9660 `D:\`, MBR/GPT + `DISKPART.EXE`). |
| Audio (`M37` / `M44-09`) | `drivers/audio/ac97_audio.c`, `drivers/audio/ac97_hw_m44.c` | **Playback-only** — Qualified for QEMU Intel ICH AC'97 (`0x8086:0x2415`) 48 kHz stereo `S16_LE` playback. Intel HDA arrives in `M77` (`v0.5.5`); capture / full-duplex audio is deferred. |
| exFAT Volume Support (`M40`) — **Shelved / Removed** | *(removed from active tree `2026-12-13` UTC, `d17fef7`)* | **Shelved indefinitely and removed** (`exfat=SHELVED_REMOVED`). Archive in `docs/M40_*`. |

## 4. Locked PE32+ DLL Export Contracts (`v0.5.4.2`)

Enforced append-only by **WO 5** (`base/subsys/contracts/*.exports.json`; `0` retired ordinals, preserving all `331` `v0.4.5` core ordinals):

- **`KERNEL32.DLL`:** `234` exports
- **`MSVCRT.DLL`:** `238` exports
- **`USER32.DLL`:** `172` exports (zero cross-import on `GDI32.DLL`)
- **`GDI32.DLL`:** `53` exports (strictly `2` PE sections: `.text` + `.edata`)
- **`WS2_32.DLL`:** `27` exports
- **`ADVAPI32.DLL`:** `18` exports
- **`CRYPT32.DLL`:** `13` exports
- **`NTDLL.DLL`:** `12` exports
- **`SHELL32.DLL`:** `12` exports
- **`BCRYPT.DLL`:** `8` exports
- **`IPHLPAPI.DLL`:** `3` exports
- **Total:** **`790` locked exports across 11 DLLs** (plus upstream Wine `10.0` `SHLWAPI.DLL` & `VERSION.DLL`, `15` MIT Tier 2 DLLs, ICU-free Qt `5.15.2` + `Qt5Svg.dll`, and isolated `styles/breeze.dll` in `\APEX\QT5\`).
