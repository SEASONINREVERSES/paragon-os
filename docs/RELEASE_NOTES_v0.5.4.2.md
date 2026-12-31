# Paragon OS v0.5.4.2 — Live-Boot Paragon Shell, Qt 5 TrueType Text Rendering & Clean Desktop

**Release:** Paragon OS v0.5.4.2 (AMD64 Developer Preview, Point Release over v0.5.4.1 — WO-M74.4 + WO-M74.3 + WO-M74.2)  
**Tag Commit:** `98b791c` | **RC Verification:** [Release Candidate Run #52945566955](https://github.com/SEASONINREVERSES/paragon-os/actions/runs/52945566955) (**10/10 Green**, bit-for-bit WO7 reproducible)  
**License:** MIT (Paragon OS kernel, shell, settings, telemetry, and theme tooling); isolated runtime plugins (`styles/breeze.dll`, `Qt5Svg.dll`, `breeze-icons`, Wine 10.0 selective DLLs) and pinned DejaVu Fonts 2.37 ship with full SPDX attribution and corresponding-source tarballs.

## Highlights

- **WO-M74.4 — Qt 5 TrueType Font Rendering, Clean Desktop & Non-Blank Text CI Gate (`b9b255d` PR #52, `98b791c` PR #53):**
  - **Crisp, Anti-Aliased Qt 5 Text Across All Apps:** Staged pinned DejaVu Fonts 2.37 (`DejaVuSans.ttf`, `DejaVuSans-Bold.ttf`, `DejaVuSansMono.ttf`) into `\APEX\FONTS\`, implemented a pure-integer Ring 0 TrueType engine (`windows/core/ttf_gdi.c`, `0` FP/SSE instructions, static `.bss` store), and exported `GetCharWidthI` (append-only ordinal `54`) in stateless 2-section `GDI32.DLL` (`['.text', '.edata']`, `54/54` exports) so `PARAGONSHELL.EXE`, `PARAGONSET.EXE`, and `PRGNMON.EXE` render sharp, properly spaced text.
  - **Clean Desktop:** Fixed `USER32.DLL` `GetDC(NULL)` screen DC and `HWND_MESSAGE` `1x1 @ (0,0)` geometry (`172/172` exports), eliminating the `#0F172A` `520x340` mystery desktop rectangle (`0 / 176,800` pixels on BGA & VirtIO-GPU).
  - **Authentic `v0.5.4.2` Screenshots & Automated Pixel CI Gate:** Recaptured `docs/assets/paragon-v054-{desktop,settings,telemetry}.png` from live `v0.5.4.2` QEMU runs and added non-blank + horizontal-span text pixel assertions to the M73 dual-backend CI gate.
- **WO-M74.3 — Live-Boot `PARAGONSHELL.EXE`, Frameless Shell & Interactive PS/2 Mouse (`9296abc`, PR #49):**
  - Default GRUB Entry 1 (`apex_mode=live`, 5-second timeout) boots directly into the frameless `\APEX\PARAGONSHELL.EXE` Breeze desktop with preserved `WS_EX_TOPMOST` taskbar Z-order, live PS/2 mouse cursor & click delivery, `Alt+F4` clean exit (`Esc` guarded), and `512M` QEMU launcher defaults.
- **WO-M74.2 — Repository Front-Door & Documentation Overhaul (`d950212`, PR #48):**
  - Refreshed `README.md`, `docs/QUICKSTART.md`, `docs/STATUS.md`, `docs/PARAGON_OS_MANUAL.md`, `docs/ROADMAP.md`, and `docs/ARCHITECTURE.md`.

## Artifacts & SHA-256 Checksums

- `apex-os-v0.5.4.2-amd64.iso` (`52.8 MiB`, `55,345,152` bytes) — `3fe42692f3ed5a22df5d40f0bb730c92e96b842b82a27a142bc65c2fa6ddf9e6`
- `apex-os-v0.5.4.2-amd64.tar.gz` (`33.7 MiB`, `35,381,610` bytes) — `f809151716386fad4728f026f76ff210f8efe7b32babc45b5ccbe03e596cda03`
- `apex-os-v0.5.4.2-amd64.zip` (`33.7 MiB`, `35,388,869` bytes) — `99c8e6fc1a2d7a394c5c2f3685a72208a2ccb2c45cc3842341f5cadce0e76622`
- `apex-os-v0.5.4.2-disk-template.img` (`512 MiB`, `536,870,912` bytes) — `592c5e5a1307b4ebf6220af4d32903f957fedb7eb01afa20e81f85cecfc6cb7f`
- `m48-wine-10.0-corresponding-source.tar.gz` — `d93cfab9d9b91f313dd4773907b7995b97854dc49b7d94d119d46f3ea5ae9b34`
- `m70-breeze-5.27.11-corresponding-source.tar.gz` — `b0e814c72da564bf40a28b6668a97a6e1f02b3e89e6ba5f080cd60420df92900`

## Compatibility & ABI Contracts

- All 11 WO 5 DLL export contracts remain strictly append-only (`791` total exports; `KERNEL32=234`, `USER32=172`, `GDI32=54`, `SHELL32=12`, `ADVAPI32=18`, `NTDLL=12`).
- `GDI32.DLL` remains a stateless 2-section PE32+ (`.text` + `.edata`), and Ring 0 remains zero FP/SSE.
- Frozen tags `v0.5.3`, `v0.5.3.1`, `v0.5.4`, and `v0.5.4.1` remain immutable.
