# Paragon OS v0.5.4.3 — Paragon CI v2 Real-GUI Verification & 5 P0 Desktop/Installer/Boot Fixes

**Release:** Paragon OS v0.5.4.3 (AMD64 Developer Preview, Point Release over v0.5.4.2 — WO-M74.5)  
**License:** MIT (Paragon OS kernel, shell, settings, telemetry, and theme tooling); isolated runtime plugins (`styles/breeze.dll`, `Qt5Svg.dll`, `breeze-icons`, Wine 10.0 selective DLLs) and pinned DejaVu Fonts 2.37 ship with full SPDX attribution and corresponding-source tarballs.

## Highlights

- **Paragon CI v2 — Real-GUI Pixel/QMP End-to-End Verification & MP4 Proof Bundles (`PR #55`, `9c436ee`):**
  - Replaced legacy milestone-only checks with a three-layer CI gate: Layer 1 fast host/build/ABI checks (`pr-fast.yml`), and Layer 2+3 real-GUI end-to-end verification (`gui-e2e-gate.yml` + `tools/ci_v2/run_gui_e2e_gate.py`) running on the **exact unmodified shipping ISO** (zero test flags) across both `limbo-512m-std` (BIOS, 512 MiB, Bochs BGA, PS/2) and `uefi-1024m-virtio` (UEFI OVMF, 1024 MiB, VirtIO-GPU, USB tablet).
  - Enforces 5 automated pixel and interactive invariants per profile with downloadable MP4 proof videos (`proof_<profile>.mp4`) and 4-column annotated contact sheets (`contact_sheet_<profile>.png`).
- **5 P0 Desktop, Input, Scheduling & Installer Fixes (`PR #55`, `9c436ee`):**
  1. **Zero Cursor Trails (`inv1_cursor_trails`):** Restored cursor save-under buffer (`windows/core/win32k.c`, `base/ntos/ke/amd64/arch64.c`) so moving the pointer leaves `0` changed/dark trail pixels across the desktop.
  2. **Zero Legacy `v0.4 APEX` Compositor Bleed (`inv2_zero_legacy_apex_leak`):** Fenced legacy Ring-0 desktop compositor drawing during Live Paragon Shell boot and called `FbconDeactivate()` before `WINLOGON.EXE` (`base/ntos/init/main64.c`, `windows/core/win32k.c`, `base/ntos/ke/amd64/arch64.c`), eliminating `#0B1120` navy cutouts and legacy taskbar leaks (`0` cutout blocks, `0.0` navy ratio).
  3. **Interactive Start Menu, `PARAGONSET.EXE` Launch & Multi-Process GUI Scheduling (`inv3_start_menu_paragonset`):** Fixed `SYSCALL64_USER_WAIT_EVENT` Ring-0 `sti; hlt` starvation by yielding idle GUI threads via 1-tick `THR64_BLOCKED_SLEEP` to `ps64_switch_or_idle_noreturn()`, routed keyboard input (`Alt+F4`) to `Win32kGetActiveWindow()`'s owner process, added `closeEvent()` clean exit logging to `PARAGONSET.EXE`, implemented xHCI `usb-tablet` HID decoding + immediate TRB re-arm (`drivers/usb/xhci.c`), and added `SetCapture` mouse redirection, `WM_MOVE`/`WM_SIZE`, and cross-process dirty repaint on window hide/destroy (`user32_pe64.c`, `arch64.c`).
  4. **Crash-Free Live Panel Layout Switching (`inv4_live_panel_layout_switch`):** Deferred `switchPreset()` via `QTimer::singleShot(0)` (`apps/paragonshell/paragonshell_main.cpp`) so switching between `Windows Traditional` and `Top Bar + Dock` completes cleanly without shell crash or respawn.
  5. **GRUB Safe/SOS Fallback & Interactive Installer Step 3 Boot Mode (`inv5_grub_sos_and_installer`):** Verified Safe/SOS Mode boot and made Installer Step 3 Boot Mode toggle (`UEFI` / `BIOS`) interactive (`base/setup/gui_installer.c`) with clean post-install reboot both with ISO attached and detached.

## Compatibility & ABI Contracts

- All 11 WO 5 DLL export contracts remain strictly append-only (`GDI32.DLL` remains a stateless 2-section PE32+ `[.text, .edata]`, and Ring 0 remains zero FP/SSE).
- Frozen tags `v0.5.3`, `v0.5.3.1`, `v0.5.4`, `v0.5.4.1`, and `v0.5.4.2` remain immutable.
