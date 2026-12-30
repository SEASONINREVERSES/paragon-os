# Paragon OS v0.5.4.2 — Live-Boot Paragon Shell, Frameless Desktop & Interactive PS/2 Mouse

**Release:** Paragon OS v0.5.4.2 (AMD64 Developer Preview, Point Release over v0.5.4.1 — WO-M74.3 + WO-M74.2)  
**License:** MIT (Paragon OS kernel, shell, settings, telemetry, and theme tooling); isolated runtime plugins (`styles/breeze.dll`, `Qt5Svg.dll`, `breeze-icons`, Wine 10.0 selective DLLs) ship with full SPDX attribution and corresponding-source tarballs.

## Why v0.5.4.2 Exists

`v0.5.4.1` delivered the full ~51 MiB integrated ISO and 512 MiB disk template with Qt 5.15.2, Breeze styling, and the Paragon UX suite, but live-booting the ISO still required manual shell invocation or booted into the legacy shell framing with `256M` launcher defaults. **v0.5.4.2** delivers the turnkey live-boot `PARAGONSHELL.EXE` experience with a frameless desktop viewport, preserved `WS_EX_TOPMOST` Breeze taskbar Z-order, interactive PS/2 mouse motion and clicking, `Alt+F4` clean exit, `512M` QEMU launcher defaults, and refreshed repository documentation and screenshots.

## Highlights

- **WO-M74.3 — Live-Boot `PARAGONSHELL.EXE`, Frameless Shell & Interactive PS/2 Mouse (`9296abc`, PR #49):**
  - **Direct Live-Boot Desktop:** Default GRUB Entry 1 (`apex_mode=live`, 5-second timeout) boots straight into the integrated `\APEX\PARAGONSHELL.EXE` Breeze desktop environment (`800x600`, `WORKAREA=0,0,800,560`) across both Bochs BGA and Virtio-GPU 2D.
  - **Frameless Shell & Taskbar Z-Order:** Removed the redundant outer window frame on the desktop viewport and fixed `Win32kBringToFront()` (`windows/core/win32k.c`) to preserve `WS_EX_TOPMOST` band ordering so clicking the desktop wallpaper never obscures the Breeze bottom panel.
  - **Interactive PS/2 Mouse & Safe Exit:** Verified live PS/2 mouse cursor tracking and left-click delivery (`WM_MOUSEMOVE`, `WM_LBUTTONDOWN`, `WM_LBUTTONUP`), ignored bare `Esc` in normal interactive sessions (`Alt+F4` triggers clean shutdown; `--ci-esc-exit` remains available for CI), and fixed `run-pe` CLI argument splitting in `launch_disk_pe64_cmdline` (`base/ntos/init/main64.c`).
  - **512M Launcher Defaults:** Updated `run-qemu.sh`, `run-qemu.bat`, and `run-qemu.ps1` to default to `512M` RAM for comfortable Qt 5.15.2 / Breeze headroom out of the box.
- **WO-M74.2 — Repository Front-Door & Documentation Overhaul (`d950212`, PR #48):**
  - Updated `README.md`, `docs/QUICKSTART.md`, `docs/STATUS.md`, `docs/PARAGON_OS_MANUAL.md`, `docs/ROADMAP.md`, and `docs/ARCHITECTURE.md` to reflect the `v0.5.4.2` live-boot shell, installer flow, and 43-gate CI baseline.
  - Refreshed `docs/assets/paragon-v054-desktop.png`, `paragon-v054-settings.png`, and `paragon-v054-telemetry.png` from verified M73 CI evidence.

## Compatibility & ABI Contracts

- All 11 WO 5 DLL export contracts remain strictly append-only (`KERNEL32=234`, `USER32=172`, `GDI32=53`, `SHELL32=12`, `ADVAPI32=18`, `NTDLL=12`).
- `GDI32.DLL` remains a stateless 2-section PE32+ (`.text` + `.edata`), and Ring 0 remains zero FP/SSE.
- Frozen tags `v0.5.3`, `v0.5.3.1`, `v0.5.4`, and `v0.5.4.1` remain immutable.
