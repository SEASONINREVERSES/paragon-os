# Paragon OS v0.5.4.3 — Paragon CI v2 Real-GUI Verification, 5 P0 Desktop/Installer/Boot Fixes & Clean Post-Close Repaint

**Release:** Paragon OS `v0.5.4.3` (AMD64 Developer Preview, Point Release over `v0.5.4.2` — `WO-M74.5`)  
**Tag / Commit:** `v0.5.4.3` (`4db1d8e13cd253b47e4fa53214946708b150d3ea`)  
**License:** MIT (Paragon OS kernel, shell, settings, telemetry, and theme tooling); isolated runtime plugins (`styles/breeze.dll`, `Qt5Svg.dll`, `breeze-icons`, Wine 10.0 selective DLLs) and pinned DejaVu Fonts 2.37 ship with full SPDX attribution and corresponding-source tarballs.

## Highlights

- **Paragon CI v2 — Real-GUI Pixel/QMP End-to-End Verification & MP4 Proof Bundles (`PR #55`, `9c436ee`; `PR #59`, `4db1d8e`):**
  - Replaced legacy milestone-only PR triggers with a three-layer CI gate: Layer 1 fast host/build/ABI checks (`pr-fast.yml`), and Layer 2+3 real-GUI end-to-end verification (`gui-e2e-gate.yml` + `tools/ci_v2/run_gui_e2e_gate.py`) running on the **exact unmodified shipping ISO** (zero test flags) across both `limbo-512m-std` (BIOS, 512 MiB, Bochs BGA, PS/2) and `uefi-1024m-virtio` (UEFI OVMF, 1024 MiB, VirtIO-GPU, USB tablet).
  - Enforces 5 automated pixel and interactive invariants per profile with downloadable MP4 proof videos (`proof_<profile>.mp4`) and 4-column annotated contact sheets (`contact_sheet_<profile>.png`).
- **5 P0 Desktop, Input, Scheduling & Installer Fixes + Frame 15 Occluder Ghosting Fix (`PR #55`..`PR #59`):**
  1. **Zero Cursor Trails (`inv1_cursor_trails`):** Restored live `hw_fb` cursor save-under buffer (`windows/core/win32k.c`, `base/ntos/ke/amd64/arch64.c`) so moving the pointer leaves `0` changed/dark trail pixels across the desktop.
  2. **Zero Legacy `v0.4 APEX` Compositor Bleed (`inv2_zero_legacy_apex_leak`):** Fenced legacy Ring-0 desktop compositor drawing during Live Paragon Shell boot and called `FbconDeactivate()` before `WINLOGON.EXE` (`base/ntos/init/main64.c`, `windows/core/win32k.c`, `base/ntos/ke/amd64/arch64.c`), eliminating `#0B1120` navy cutouts and legacy taskbar leaks (`0` cutout blocks, `0.0` navy ratio).
  3. **Interactive Start Menu, `PARAGONSET.EXE` Launch, Multi-Process GUI Scheduling & Clean Post-Close Repaint (`inv3_start_menu_paragonset`):** Fixed `SYSCALL64_USER_WAIT_EVENT` Ring-0 `sti; hlt` starvation, routed `Alt+F4` to `Win32kGetActiveWindow()`'s owner process, added `closeEvent()` clean exit logging to `PARAGONSET.EXE`, implemented xHCI `usb-tablet` HID decoding + immediate TRB re-arm (`drivers/usb/xhci.c`), added `SetCapture` mouse redirection and `WM_MOVE`/`WM_SIZE`, and added `&& g_Windows[i].Visible` to `win32k_collect_occluders()`, `Win32kDestroyWindow()`, and `Win32kGetTopmostWindow()` (`windows/core/win32k.c`) so hidden Qt5 `QMenu` popups never punch clipping holes in `DesktopWindow` repaints (`13,957 -> 0` stale pixels across desktop, Start menu, and taskbar).
  4. **Crash-Free Live Panel Layout Switching (`inv4_live_panel_layout_switch`):** Deferred `switchPreset()` via `QTimer::singleShot(0)` (`apps/paragonshell/paragonshell_main.cpp`) so switching between `Windows Traditional` and `Top Bar + Floating Dock` completes cleanly without shell crash or respawn.
  5. **GRUB `/SOS` Verbose Boot, Interactive Installer Step 3 Boot Mode & Post-Install Reboot (`inv5_grub_sos_and_installer`):** Verified `/SOS` verbose boot into desktop, made Installer Step 3 Boot Mode toggle (`UEFI` / `BIOS`) interactive (`base/setup/gui_installer.c`), and verified clean post-install reboot both with ISO attached and detached.
  6. **M49 Pool Leak & Release Splash Clean-Up (`PR #57`, `PR #59`):** Replaced lazy 1024-byte `'Sw74'` pool allocation in `drivers/video/bga_fb.c` with static `g_VideoDirtyRects[M74_DIRTY_DEFAULT_CAP]` (0-byte leak in M49 soak) and updated the release boot splash label in `windows/core/splash.c` to `PARAGON OS V0.5.4.3`.

## Qualification & Proof Runs (`main @ 4db1d8e`)

- **Paragon CI v2 — Layer 1 (`pr-fast.yml`):** [Run 53279155983](https://github.com/SEASONINREVERSES/paragon-os/actions/runs/53279155983) — **SUCCESS**
- **Paragon CI v2 — Layer 2+3 (`gui-e2e-gate.yml`):** [Run 53279156009](https://github.com/SEASONINREVERSES/paragon-os/actions/runs/53279156009) — **SUCCESS** (`limbo-512m-std` & `uefi-1024m-virtio`, `0/0/0` post-close diff)
- **Release Candidate Qualification (`release-candidate.yml`, `expected_version=0.5.4.3`):** [Run 53279161765](https://github.com/SEASONINREVERSES/paragon-os/actions/runs/53279161765) — **10/10 SUCCESS** (WO7 bit-for-bit double-build, M68.4 3-VM BIOS/UEFI install, M30+WO6, M46, M47, M48, M49, M73)

## Published Release Assets (`v0.5.4.3`, Tag `4db1d8e`)

| File | Size | SHA-256 |
| --- | --- | --- |
| `apex-os-v0.5.4.3-amd64.iso` | 52.8 MiB (55,363,584 B) | `7e2ae2d61871a847ed94fd10385103eb79febe8b316f4842b14b4cb4dff597d1` |
| `apex-os-v0.5.4.3-amd64.tar.gz` | 33.7 MiB (35,383,003 B) | `4a83c1209b34820ed4b6f4b4c465a0e72d8c453b178fd4afe0f794924cdb8476` |
| `apex-os-v0.5.4.3-amd64.zip` | 33.8 MiB (35,392,832 B) | `3e1aef9be35223f2c0b48e2a2453dddeb4d2b4e9d10ffffc9265adb2aa25a5ec` |
| `apex-os-v0.5.4.3-disk-template.img` | 512.0 MiB (536,870,912 B) | `4e050c0460dea0507947312f25e4d1dcb5857539a266906c4aff1db57a689c2f` |
| `m48-wine-10.0-corresponding-source.tar.gz` | 99.5 KiB (101,914 B) | `5511eb1e9915f1be30f01aade9a5999dd57c37939071ab49a2c36f2c0c1dc24e` |
| `m70-breeze-5.27.11-corresponding-source.tar.gz` | 146.5 KiB (150,051 B) | `b0e814c72da564bf40a28b6668a97a6e1f02b3e89e6ba5f080cd60420df92900` |

## Compatibility & ABI Contracts

- All 11 WO 5 DLL export contracts remain strictly append-only (`GDI32.DLL` remains a stateless 2-section PE32+ `[.text, .edata]`, and Ring 0 remains zero FP/SSE).
- Frozen tags `v0.5.3`, `v0.5.3.1`, `v0.5.4`, `v0.5.4.1`, and `v0.5.4.2` (`98b791c`) remain immutable.
