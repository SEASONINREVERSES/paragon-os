# Paragon OS Architecture (`v0.5.4.2` — AMD64 NT-Oriented OS)

Paragon OS is an MIT-licensed (for original Paragon OS code; source-informed components follow repository provenance tracking and are not labeled clean-room), Windows NT-oriented 64-bit (`amd64` / `x86-64`) operating system designed and qualified for QEMU (`-machine pc` Legacy BIOS and `-machine q35` 64-bit UEFI OVMF). **AMD64 is the sole actively developed kernel target** (`Makefile`: `ARCH ?= amd64`, requiring **GNU Make `4.3+`**); the standalone i386 (`x86-32`) kernel is formally deprecated and frozen at tag `i386-freeze-v0.2.38c` (`42b154e`).

## 1. Dual Legacy BIOS & 64-Bit UEFI Boot (`M60`–`M68.4`, `WO-M74.1`)

- **Bootstrap (`base/boot/amd64/boot64.S`, `base/boot/multiboot2.c`):** Loaded by GNU GRUB `2.14` via **Multiboot v1** (`0x2BADB002`, Legacy BIOS `i386-pc`) or **Multiboot2** (`0xE85250D6`, 64-bit UEFI `x86_64-efi` with GOP framebuffer and ACPI RSDP handoff). Initializes 4-level paging (`PML4`) with a **4 GiB early direct physical map** at `0xFFFF800000000000` (`PML4[256]`) and the higher-half kernel image at `0xFFFFFFFF80000000` (`PML4[511]`). Enables `PAE`, `LME`, `NXE`, `SCE`, `WP`, and transitions to 64-bit Long Mode before calling `KiSystemStartup64`.
- **Bootable Integrated Installer ISO & Independent Installed Boot:** A single **51.0 MiB** hybrid GNU GRUB `2.14` ISO (`GPL-3.0-or-later`, SHA-256 + OpenPGP primary-key verified) embeds `/INSTALL/PARAGON.PKG` + `INSTALL.MAN` (**384 verified entries**, **41.8 MiB**) and supports both Legacy BIOS MBR (`i386-pc`) and **64-bit UEFI OVMF GPT/ESP** (`x86_64-efi` `\EFI\BOOT\BOOTX64.EFI`) clean installation onto IDE ATA, SATA/AHCI (`ich9-ahci`), NVMe (`-device nvme`), and VirtIO-SCSI disks with zero side-loading.
- **Kernel Command-Line Modes (`base/ntos/init/main64.c`):**
  - `apex_mode=release` *(hotkey `r`, 5s GRUB default)*: Non-destructive boot mounting storage + `\APEX\SYSTEM.HIV`, verifying required runtime files, and launching `WINLOGON.EXE` → `PARAGONSHELL.EXE` (live desktop or installed desktop after `OOBE.EXE`).
  - `apex_mode=install` *(hotkey `i`)*: Launches the 6-page graphical installer (`base/setup/gui_installer.c` + `install_engine_m68.c`) with zero-write cancel (`Esc`) and SHA-256 streaming extraction.
  - `apex_mode=diag` *(hotkey `d`)*: Drops directly to the `apex64-krnl>` diagnostic serial shell (`boot-info`, `mm-stats`, `pool-tags`, `exec-stats`, `locks`, `win32k-stats`, `winlogon-stats`, `m74-bench`, `disk-list`, `ahci-info`, `nvme-info`, `vscsi-info`, `mcfg-info`, `net-dhcp`, `usb-info`, `cd-info`, `cmd`, `run-pe`, `gui-release`, `inst-gui`, `shutdown`).
  - `apex_verbose=1` *(hotkey `s`)*: Verbose Boot (`/SOS`) via RAM-buffered `fbcon.c` (zero VRAM readbacks), 128 KiB zero-heap `klog64.c` ring buffer, and `\APEX\NTBTLOG.TXT` rotation.

## 2. Executive, Memory Manager & NT Fundamentals (`M65`–`M68`, `WO-M74.1`)

- **Memory Manager (`base/ntos/mm/amd64/vmm64.c`, `M65`):**
  - Strict **W^X** (zero `RWE` `LOAD` segments in `apex_krnl64.elf`, `elf_phys_end=0x00BD27E4`), zero Ring 0 FP/SSE instructions (`objdump -d` audited), and hardware **NX** (`EFER.NXE`).
  - Per-process **Virtual Address Descriptor (VAD)** table with 64 KiB null-guard enforcement, demand-zero `VirtualAlloc` commit, `256 KiB` guard-page thread stacks (`STATUS_STACK_OVERFLOW`), `2.5 GiB` Ring 3 rebase VA arena, `O(1)`-pool page-backed streaming PE64 loader (`>= 34 MiB`, `64`-module loader table, topological `DllMain`, PE32+ static TLS dir 9, 8 KiB worker TEBs with mapped `TlsSlots[64]`), dynamic multi-segment `Heap*`/`MSVCRT` allocators, **4-state PFN** (`Free`, `Zeroed`, `Active`, `Standby`) with global Commit Charge vs. Commit Limit, kernel **Section Objects** (`CreateFileMapping`/`MapViewOfFile` shared & `FILE_MAP_COPY` COW), and 4-byte ASCII kernel **Pool Tagging** (`mm-stats`, `pool-tags`).
- **Executive Concurrency, IOCP, WDM & Verifier (`M66`):**
  - Preemptive blocking scheduler (`base/ntos/ke/amd64/sched64.c`, `ctx64.S`, `FXSAVE`/`FXRSTOR`, `TEB64`, RDTSC cycle accounting, variable-priority boost/decay).
  - Ring 3 atomic spin `CRITICAL_SECTION` (`InitializeCriticalSectionAndSpinCount`), **I/O Completion Ports** (`CreateIoCompletionPort`, `PostQueuedCompletionStatus`, `GetQueuedCompletionStatus(Ex)`, `OVERLAPPED.hEvent` bit-0 bypass, `CancelSynchronousIo`), **`ERESOURCE`** reader/writer locks with hierarchy checks (`locks`), 1-second per-device I/O timers, WDM Bus **PDO→FDO** device lifecycle, opt-in **Kernel Verifier** (Special Pool, Force IRQL, Low Resource OOM, Disk Integrity), and `O(1)` PE64 Export Hint-Index lookup with `.local` probing and `\APEX\`-before-`\APEX\QT5\` non-Qt priority.
- **Fault Containment, Lucovsky SEH & Out-of-Process Crash Capture (`base/ntos/ke/amd64/arch64.c`, `m68_seh_winlogon.c`, `sys_m68.c`, `M68`):**
  - Fast `SYSCALL`/`SYSRET` ABI, **zero `KeUserModeCallback` upcalls** (`ke_cb=0`), explicit `ProbeForRead`/`ProbeForWrite`, Lucovsky 1st/2nd-chance SEH (filter-before-unwind + `AbnormalTermination()`), `.pdata`/`UNWIND_INFO` stack traces (`[DBG_CRASH]`/`[DBG_FRAME]`), and Ring 0 out-of-process crash capture emitting a 128 KiB `'MDMP'` minidump header (+ 16 KiB `klog64` tail) while reclaiming all pages, handles, and pool allocations with zero leaks (`docs/WO6_LIFECYCLE_CONTRACT.md`).

## 3. User-Mode PE32+ Subsystem (`11` Locked DLLs / `790` Exports)

User-mode applications are standard 64-bit Windows PE32+ images compiled with `x86_64-w64-mingw32-gcc` (requiring `.reloc`; fixed-base loading is refused). All `11` Paragon OS PE64 DLLs are enforced append-only by **WO 5** (`base/subsys/contracts/*.exports.json`; `0` retired ordinals, preserving all `331` `v0.4.5` core ordinals):

| DLL | Locked Exports | Key Scope |
| :--- | ---: | :--- |
| `KERNEL32.DLL` | `234` | Files/VFAT LFN, pipes, processes/threads, VAD/Heap/Sections, IOCP, sync, console I/O, `[ODS]` |
| `MSVCRT.DLL` | `238` | Buffered `stdio`, dynamic slab heap, strings, `qsort`/`bsearch`, process/CRT helpers |
| `USER32.DLL` | `172` | Window classes, per-thread input queues, controls, Win32 Clipboard, layered windows, shell contracts, PS/2 modifier state (zero cross-import on `GDI32.DLL`) |
| `GDI32.DLL` | `53` | 1,024-slot Shadow GDI handles, zero-copy DIBs, batching, GIQ rasterizer, ARGB compositing (strictly 2 PE sections: `.text` + `.edata`) |
| `WS2_32.DLL` | `27` | WinSock2 TCP/UDP/DNS, `select`, socket timeouts & native `ReadFile`/`WriteFile` handles |
| `ADVAPI32.DLL` | `18` | Registry access, `RegNotifyChangeKeyValue`, `LastKnownGood`, service/crypto helpers |
| `CRYPT32.DLL` | `13` | Certificate store, Base64, DPAPI envelope |
| `NTDLL.DLL` | `12` | Native NT runtime helpers, SEH/unwind, CSPRNG bridge, `SystemKernelLogInformation` |
| `SHELL32.DLL` | `12` | `ShellExecuteExW`, `SHAppBarMessage`, `SHGetFolderPathW`, `CommandLineToArgvW`, `SHFileOperationW`, `Shell_NotifyIconA/W` |
| `BCRYPT.DLL` | `8` | ChaCha20 CSPRNG (`RDRAND` + `RDTSC`) + FIPS 180-4 SHA-256 |
| `IPHLPAPI.DLL` | `3` | `GetAdaptersInfo`, `GetNetworkParams`, `GetBestInterface` |

- **Bundled Upstream Runtimes (`\APEX\QT5\`):** Unmodified upstream **Wine `10.0`** (`LGPL-2.1-or-later`) `SHLWAPI.DLL` & `VERSION.DLL`, upstream ICU-free **Qt `5.15.2`** (`LGPL-3.0-only`: `Qt5Core`, `Qt5Gui`, `Qt5Widgets`, `Qt5Svg`, `platforms\qwindows.dll`, `imageformats\qsvg.dll`, `iconengines\qsvgicon.dll`), isolated **KDE Breeze `5.27.11`** (`styles\breeze.dll`) + curated `breeze-icons`, `15` MIT Tier 2 DLLs, and MinGW runtime DLLs.
- **Ring 3 Desktop Shell & Applications (`\APEX\`):**
  - **`WINLOGON.EXE`** (crash-only supervisor: 2× abnormal-crash respawn, 3× `CMD.EXE` fallback, `LastKnownGood` rollback) & **`OOBE.EXE`** (First-Boot Setup + Desktop Style Picker).
  - **`PARAGONSHELL.EXE`** (modular multi-panel Qt `5.15.2` + Breeze desktop shell, 4 layout presets, `IParagonWidget` ABI + 10 starter widget DLLs), **`PARAGONSET.EXE`** (6-tab appearance & wallpaper settings + sandboxed offline `.zip`/`.tar.gz`/`.tar.xz` theme importer), **`PRGNMON.EXE`** (split-pane kernel telemetry terminal), and **`KLOG.EXE`** (CLI klog reader).
  - Core & Legacy Win32 tools: **`PRGNDESK.EXE`** (lightweight fallback shell), **`APEXEXP.EXE`** (File Explorer), **`APEXTMGR.EXE`** (Task Manager), **`DISKPART.EXE`** (MBR/GPT partitioner & formatter), **`CMD.EXE`** (CP/M–DOS shell & `.bat` engine), **`APEXWEB.EXE`** (HTTP/1.1 browser + UXP `MPL-2.0` staging), **`EXTM28.EXE`** (APEX DOC STUDIO), and pinned unmodified `MD2HTML.EXE`, `MINIGZIP.EXE`, `XXD.EXE`.

## 4. Storage, Networking, Audio, Display & `win32k` (`M46`–`M74`)

- **Unified Storage (`drivers/storage/apex_blk.c`, `apex_vol.c`, `M59` & `M61`–`M64`, `WO-M74.1`):**
  - Uniform block/volume layer hosting **SATA/AHCI 1.3.1** (`drivers/storage/ahci.c`), **NVMe 1.4** (`drivers/storage/nvme.c` + ACPI `MCFG` / PCIe ECAM / MSI-X affinity + hardened 50M CQ polling), **VirtIO-SCSI 1.0+** (`drivers/storage/virtio_scsi.c` sharing `scsi_core.c` with ATAPI & USB MSC), **IDE ATA PIO** (`ata_pio.c`), **ATAPI CD-ROM** (`atapi.c`), and **USB xHCI Mass Storage** (`drivers/usb/xhci.c`).
  - Filesystems: `512 MiB` writable **FAT32 with full VFAT LFN** (`C:\`, `fsck.fat -n` clean), writable **`ext2`** bootable root (`e2fsck -fn` clean), and read-only **ISO9660** (`D:\`). **exFAT (M40) is shelved indefinitely and removed (`exfat=SHELVED_REMOVED`).**
- **Networking & Audio:**
  - **Networking (`M53`, `M66`):** Persistent QEMU RTL8139 (`0x10EC:0x8139`) TCP/IPv4 stack with DHCPv4, ARP, RFC 1035 DNS, and Ring 3 WinSock2 over QEMU SLIRP (`-netdev user`).
  - **Audio (`M37` / `M44-09`):** Playback-only Intel ICH AC'97 (`0x8086:0x2415`, 48 kHz stereo `S16_LE`); Intel HDA arrives in `M77`.
- **Display, `win32k`, `paragon-deco` & M74 SWAR Compositor (`drivers/video/`, `windows/core/`, `lib/paragon_theme/`):**
  - Automatic triple-backend display priority: **PCI `virtio-gpu` 2D** -> **UEFI GOP Linear Framebuffer** -> **Bochs BGA** (`800×600`, `1024×768`, `1280×720` at 32-bpp, double-buffered).
  - **`paragon-deco` (`windows/core/paragon_deco.c`, `M69`):** Baked 32-bpp ARGB window-frame and caption-button compositor in `win32k.sys` covering both Qt and native Win32 windows (zero SVG/XML or FP/SSE in Ring 0) + 32-bpp ARGB `HCURSOR` pipeline.
  - **M74 2D Compositing Performance (`apex_m74_swar.h`, `atlas_cache.cpp`):** Ring 0 64-bit integer SWAR 2-pixel premultiplied ARGB compositing + `'Sw74'` dirty-rect coalescer (1.96× BGA / 3.19× virtio-gpu 2D speedup, 96.88% flush reduction) paired with Ring 3 SSE2 blending and a bounded `<= 8 MiB` DPI-tiered (`96`/`120`/`144`/`192` DPI) SVG/pixmap LRU atlas cache.
  - PS/2 + PCI USB xHCI 1.1 HID keyboard/mouse, kernel-backed Win32 Clipboard, 1,024-slot per-process Shadow GDI table, zero-copy DIBs, GDI batching, GIQ integer rasterizer, per-thread input queues with key-up headroom, frosted hung windows, and standard Win32 shell contracts (`SPI_SETWORKAREA`, `SHAppBarMessage`, Z-order bands, `RegisterShellHookWindow`).
- **Automated CI & Reproducibility:** `41` GitHub Actions workflows (`43` PR checks) plus Nightly and Release Candidate (`release-candidate.yml`) gates enforcing host ASan+UBSan suites, Ring 0 zero-FP/SSE `objdump -d` audits, WO 5 ABI contracts, WO 6 zero-leak recovery, and WO 7 digest-pinned offline double-builds.

## 5. Retained Shared & PE32 Compatibility Infrastructure

Zero i386 source files have been deleted. Shared definitions (`public/include/apex_pe.h`), the PE32 loader (`base/ntos/mm/pe.c`), and 32-bit host tests/fuzzers (`tools/host_pe32test.c`, `tools/host_ldrtest.c`, `tools/host_ldrfuzz.c`) remain actively maintained and required in CI to support future PE32-on-AMD64 (`WoW64`-style) work. See `docs/I386_SHARED_CODE_AUDIT.md` and `docs/PE32_ON_AMD64_COMPATIBILITY_PLAN.md`.
