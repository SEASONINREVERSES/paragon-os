# Paragon OS v0.5.4 — Paragon UX Desktop Overhaul

**Release:** Paragon OS v0.5.4 (AMD64 Developer Preview, Milestones M69–M73)
**License:** MIT (Paragon OS kernel, shell, settings, telemetry, and theme tooling); isolated runtime plugins (`styles/breeze.dll`, `Qt5Svg.dll`, `breeze-icons`) ship with full SPDX and corresponding-source compliance.

## Highlights

- **M69 — Native Window Decorations, ARGB Cursors & System Tray (`a4e728c`, PR #40):**
  - `paragon-deco` baked 32-bpp ARGB window-frame and caption-button compositor in `win32k.sys` covering both Qt and native Win32 windows with zero SVG/XML or FP/SSE in Ring 0.
  - 32-bpp ARGB `HCURSOR` pipeline with MIT Xcursor parser (`lib/paragon_xcursor/xcursor.c`).
  - `Shell_NotifyIconA/W` (SHELL32 ordinals 11–12) system-tray IPC bridge.
- **M70 — Qt 5.15.2 Styling Runtime (`4dea9bc`, PR #41):**
  - `Qt5Svg.dll` (LGPL-3.0-only), MIT KDE `.colors` parser and `.svg`/`.svgz` palette-tinting engine, isolated upstream `plasma/breeze` `QStylePlugin` (`\APEX\QT5\styles\breeze.dll`), and curated `breeze-icons`.
- **M71 — Modular Multi-Panel Desktop Shell (`6b11408`, PR #42):**
  - `PARAGONSHELL.EXE` with `panels.json`, multi-edge `SPI_SETWORKAREA` solver, 4 layout presets (`windows-traditional`, `top-bar-dock`, `gnome2-split`, `unity-style`), `IParagonWidget` ABI + 10 starter widget DLLs (`w_launch.dll`..`w_spacer.dll`), and `WINLOGON.EXE` crash-only supervision.
- **M72 — Appearance Settings, Sandboxed Theme Importer & Telemetry Terminal (`cf0b8ea`, PR #43):**
  - `PARAGONSET.EXE`: 6-tab Qt 5.15.2 + Breeze settings app (`Colors`, `Style`, `Decorations`, `Icons`, `Cursors`, `Panels`), Wallpaper Picker (`fill`/`fit`/`center`/`solid`) with 3 bundled MIT SVG wallpapers, atomic `SYSTEM.HIV` persistence + `WM_SETTINGCHANGE` broadcast, Import Theme Pack, and Reset to Defaults.
  - Sandboxed offline `.zip`/`.tar.gz`/`.tar.xz` theme importer (`lib/paragon_theme/archive_importer.c`, `xz_decode.c`) with two-phase validation, extension + Xcursor magic allowlist, path-traversal/bomb rejection, and FAT32 symlink flattening.
  - `PRGNMON.EXE`: split-pane Qt 5.15.2 telemetry terminal over locked Ring-3 syscalls (`seq_id=0` boot replay, `delta-ms`, severity color coding, tag filter, live pool/PFN strip, FAT32 export) + lock-free `Ctrl+Alt+F12` klog hang-dump in `fbcon.c`.
  - Declarative `\APEX\CONFIG\apps.json` registry, PS/2 modifier propagation into `USER32.DLL` `GetKeyState`/`GetKeyboardState`, and global desktop keyboard shortcuts (`Alt+Tab`, `Win+D`, `Ctrl+Esc`/`Super`, `Ctrl+Shift+Esc`).
- **M73 — Unified Packaging, OOBE Desktop Style Picker, VirtIO-SCSI Hardening & Release Gate:**
  - Unified `m73-v054-v1` payload manifest (`\APEX\CONFIG\apps.json`, `\APEX\PARAGON\WALLPAPERS\*`, `\APEX\PARAGON\THEMES\COLORS\*`) and default `Winlogon\Shell` cutover to `\APEX\PARAGONSHELL.EXE` (preserving `\APEX\PRGNDESK.EXE` as lightweight fallback and `\APEX\CMD.EXE` as 3x crash-loop safety net).
  - First-Boot Desktop Style & Layout Preset selector in `OOBE.EXE` persisting `HKLM\SOFTWARE\Paragon\Appearance` and `\APEX\USERS\<User>\panels.json`.
  - Hardened `VSCSI_POLL_TIMEOUT` + `pause` in `drivers/storage/virtio_scsi.c` eliminating intermittent `STATUS_DEVICE_BUSY` timeouts under QEMU TCG load.
  - Dual-backend (`BGA` + `virtio-gpu 2D`) M73 UX & WO 6 `PARAGONSHELL.EXE` crash-recovery/3x-fallback qualification gate wired into `release-candidate.yml`.

## Compatibility & ABI Contracts

- All 11 WO 5 DLL export contracts remain strictly append-only (`KERNEL32=234`, `USER32=172`, `GDI32=53`, `SHELL32=12`, `ADVAPI32=18`, `NTDLL=12`).
- Legacy internal paths and symbols (`\APEX\`, `APEXEXP.EXE`, `APEXTMGR.EXE`, `APEXWEB.EXE`) are preserved verbatim.
- `v0.5.3` and `v0.5.3.1` tags remain immutable.
