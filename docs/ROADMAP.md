# Paragon OS Roadmap (`v0.5.4.2` & Beyond)

This roadmap tracks the completed **`v0.5.1`–`v0.5.4.2` (`M51`–`M74.3`)** milestone series and the locked **`v0.5.5`–`v0.5.7` (`M75`–`M87`)** multi-release engineering plan, plus the **`v0.5.8` / `v0.6.0`** 3D graphics horizon. Complete historical records (`M1`–`M50`) and earlier baselines (`v0.4.0`–`v0.5.0`, frozen `i386-freeze-v0.2.38c`) are preserved in [`docs/HISTORY.md`](HISTORY.md).

## Binding Engineering & Distribution Rules

- **AMD64 Sole Active Kernel:** All active kernel work targets **AMD64 (`x86_64`)** (`ARCH ?= amd64`, GNU Make `4.3+`). Standalone i386 remains frozen at `i386-freeze-v0.2.38c` (`42b154e`, mirrored in [`SEASONINREVERSES/paragon-os-i386`](https://github.com/SEASONINREVERSES/paragon-os-i386)) with build-only smoke in CI.
- **Fail-Closed Integrated Bundling & Two-Tier CI (`v0.5.4.1+`):** Every published GitHub Release ships the complete integrated runtime (Qt `5.15.2`, Wine `10.0`, Tier 2 DLLs, isolated Breeze/Kvantum styles, icons, and Paragon UX apps) inside `/INSTALL/PARAGON.PKG` + `INSTALL.MAN` plus reproducible GPL/LGPL corresponding-source tarballs. Routine feature PRs run fast scoped subsystem CI; full integrated ISO double-builds (`release-candidate.yml`) run strictly at Release Candidate gates (`v0.5.4.1`, `v0.5.5`, `v0.5.6`, `v0.5.7`).
- **Strict MIT / Copyleft License Fencing:** All Paragon OS kernel, shell, `paragon-deco`, and native app code remains MIT. Upstream copyleft plugins (`breeze.dll`, `kvantum.dll`, `Qt5Svg.dll`, Wine `10.0`) ship exclusively as isolated dynamically loaded DLLs under `\APEX\QT5\`, tracked in `third_party/UPSTREAM_MANIFEST.json` and `THIRD_PARTY_LICENSES.md`.
- **ABI & Security Invariants:** Preserve all `331` locked `v0.4.5` core DLL ordinals plus append-only WO 5 contracts across all 11 PE64 DLLs (`790` locked exports at `v0.5.4.2`), stateless 2-section `GDI32.DLL`, strict kernel W^X and `EFER.NXE`, zero Ring 0 FP/SSE instructions, zero `KeUserModeCallback()`, and zero-leak Ring 3 teardown (WO 6).
- **3D & OpenGL Host Scope Policy:** Software OpenGL (`v0.5.8`) targets Mesa Gallium `softpipe` -> `llvmpipe`. Hardware-accelerated 3D (`v0.6.0`) targets strictly **x86_64 Linux + KVM** hosts (`virtio-gpu-gl`, Venus+Zink primary, VirGL secondary). Android / Termux / WHPX 3D hosts are permanently out of scope.
- **Immutable Tags:** Published Git tags (`v0.4.5`–`v0.5.4.1`) are never rewritten; fixes always land as forward commits or point releases.

## Completed Release Cycle: `v0.5.4` – `v0.5.4.2` (`M69` – `M74.3`)

| Milestone | Scope | Key Deliverables & CI Qualification | Status |
| :--- | :--- | :--- | :--- |
| **M69** | **Window Decorations, ARGB Cursors & System Tray** | `paragon-deco` 32-bpp ARGB window-frame/caption compositor in `win32k.sys`, 32-bpp ARGB `HCURSOR` + MIT Xcursor parser, `Shell_NotifyIconA/W` (SHELL32 ordinals 11–12). | **Complete** (`a4e728c`, PR #40) |
| **M70** | **Qt `5.15.2` Styling Runtime & Breeze** | `Qt5Svg.dll` (LGPL-3.0-only), MIT KDE `.colors` parser & `.svg`/`.svgz` tinting, isolated `styles/breeze.dll`, curated `breeze-icons`. | **Complete** (`4dea9bc`, PR #41) |
| **M71** | **Modular Multi-Panel Shell (`PARAGONSHELL.EXE`)** | `PARAGONSHELL.EXE` with `panels.json`, multi-edge `SPI_SETWORKAREA`, 4 layout presets, `IParagonWidget` ABI + 10 starter widget DLLs, `WINLOGON.EXE` crash-only supervision. | **Complete** (`6b11408`, PR #42) |
| **M72** | **Settings (`PARAGONSET.EXE`), Theme Importer & Telemetry (`PRGNMON.EXE`)** | 6-tab `PARAGONSET.EXE` + 3 MIT SVG wallpapers + `SYSTEM.HIV` persistence, sandboxed offline `.zip`/`.tar.gz`/`.tar.xz` theme importer, `PRGNMON.EXE` split-pane telemetry + `Ctrl+Alt+F12` hang-dump, `apps.json`, global hotkeys. | **Complete** (`cf0b8ea`, PR #43) |
| **M73** | **Unified Packaging, OOBE Style Picker & Dual-Backend UX Gate** | Default `Winlogon\Shell` cutover to `\APEX\PARAGONSHELL.EXE`, OOBE Desktop Style Picker, VirtIO-SCSI timeout hardening, dual-backend M73 UX + WO 6 crash-recovery gate (`v0.5.4` at `97da42c`, PR #44). | **Complete** (`97da42c`, PR #44) |
| **M74** | **2D Compositing & DPI-Tiered Atlas Performance** | Ring 0 64-bit integer SWAR compositor + `'Sw74'` dirty-rect coalescer (1.96× BGA / 3.19× virtio-gpu 2D speedup; 96.88% flush reduction); Ring 3 SSE2 + <=8 MiB DPI-tiered atlas cache. | **Complete** (`d1c8bc0`, PR #45) |
| **WO-M74.1** | **Full Integrated Release ISO & Fail-Closed Packaging (`v0.5.4.1`)** | Unified `release-candidate.yml` shipping the 51.0 MiB integrated ISO & 512 MiB disk template (384 `INSTALL.MAN`/`PARAGON.PKG` entries, 41.8 MiB), fail-closed `m74-1-v054-1-v1` manifest, GPL/LGPL corresponding-source tarballs, and exact-ISO zero-side-loading 3-VM E2E proof. | **Complete** (`4527f90` PR #46; `v0.5.4.1` at `22dba4b` PR #47) |
| **WO-M74.3** | **Live-Boot `PARAGONSHELL`, 512M Default, Frameless Shell & PS/2 Mouse (`v0.5.4.2`)** | Default live-boot routing to `PARAGONSHELL.EXE`, 512 MiB launcher default, 5s GRUB menu, frameless shell geometry + `WS_EX_TOPMOST` Z-order, interactive PS/2 mouse/cursor pipeline, and `Alt+F4` clean exit (`Esc` guarded). | **Complete** (`9296abc`, PR #49) |

## Locked Roadmap: `v0.5.5` — UX Polish, Kvantum & Audio (`M75` – `M77`)

| Milestone | Scope | Key Planned Deliverables | Primary CI Gate |
| :--- | :--- | :--- | :--- |
| **M75** | **Isolated Kvantum SVG `QStylePlugin` & Importer Expansion** | Reproducible X11-stripped Qt 5.15.2 `\APEX\QT5\styles\kvantum.dll` (GPL-3.0-or-later) + `m75-kvantum-corresponding-source.tar.gz`, automatic `[WM]` sync to `paragon-deco`, `.kvconfig` support in `archive_importer.c`, 2 curated sample themes (Light + Dark). | `m75-kvantum-style-plugin.yml` |
| **M76** | **Window Snapping, Auto-Hide Docks, `NIF_INFO` Toasts & DPI Scaling** | Native `win32k.sys` half-screen/edge snapping (`Win+Left/Right/Up/Down` + drag), `panels.json` `auto-hide`/`dodge-windows`, optional `panel-background.svgz`, `Shell_NotifyIcon` `NIF_INFO` toast popups, `PARAGONSET.EXE` live resolution + `96`/`120`/`144` DPI toggle. | `m76-shell-snap-toast-dpi.yml` |
| **M77** | **Intel HD Audio (`intel-hda`) + `w_audio.dll` & `v0.5.5` RC Gate** | PCI Intel HDA driver (`drivers/audio/intel_hda.c`, pool tag `'Hd77'`) on Q35 alongside AC'97 fallback, `w_audio.dll` (`IParagonWidget` #11) volume/mute widget, and full `v0.5.5` RC qualification. | `m77-v055-ux-rc.yml` + `release-candidate.yml` |

## Locked Roadmap: `v0.5.6` — Daily-Driver Desktop Suite & Platform Ergonomics (`M78` – `M82`)

| Milestone | Scope | Key Planned Deliverables | Primary CI Gate |
| :--- | :--- | :--- | :--- |
| **M78** | **File Associations & `PRGNFILES.EXE`** | `HKLM\SOFTWARE\Classes` associations + append-only `ShellExecuteExW`, clean MIT Qt `5.15.2` file manager (`\APEX\PRGNFILES.EXE`) with USB eject and theme-pack import (legacy `APEXEXP.EXE` preserved). | `m78-prgnfiles-assoc.yml` |
| **M79** | **Native Qt Utility Trio (`PRGNEDIT`, `PRGNVIEW`, `PRGNTERM`)** | Tabbed UTF-8 editor (`PRGNEDIT.EXE`), PNG/BMP/SVG viewer + Set Wallpaper (`PRGNVIEW.EXE`), and Ring 3 pipe terminal frontend over `CMD.EXE` (`PRGNTERM.EXE`, zero Ring 0 POSIX PTY). | `m79-qt-utility-suite.yml` |
| **M80** | **Modern Networking (`virtio-net-pci`) & TLS Root CA Store** | VirtIO 1.0 PCI NIC driver (`drivers/net/virtio_net.c`, `'Vn80'`, RTL8139 fallback retained), pinned Mozilla `cacert.pem` for `CRYPT32.DLL`, and `PARAGONSET.EXE` Network & Diagnostics tab. | `m80-virtio-net-tls.yml` |
| **M81** | **Storage Headroom Overhaul (`512 MiB` → `1 GiB`)** | Sparse-friendly 1 GiB release disk template, dynamic `INSTALL.MAN` capacity math, and `>= 500 MiB` post-install headroom for `paragon-browser`. | `m81-1gib-media-headroom.yml` |
| **M82** | **`v0.5.6` Daily-Driver Suite E2E & Release Gate** | End-to-end daily-driver QMP qualification across all new apps + `virtio-net` + WO 6/7 + 3-VM BIOS/UEFI E2E and `v0.5.6` publication. | `m82-v056-suite-rc.yml` + `release-candidate.yml` |

## Locked Roadmap: `v0.5.7` — `paragon-browser` Win32/NT Bridge & Bring-Up (`M83` – `M87`)

| Milestone | Scope | Key Planned Deliverables | Primary CI Gate |
| :--- | :--- | :--- | :--- |
| **M83** | **413-Symbol Audit & Executive/Threading Bridge** | Automated `paragon-browser` (UXP/Goanna) gap-delta CI + append-only `KERNEL32`/`NTDLL`/`ADVAPI32` wave. | `m83-uxp-exec-bridge.yml` |
| **M84** | **Windowing, GDI & UI Theme Bridge** | Append-only `USER32`/stateless 2-section `GDI32` stubs + Tier-2 `UXTHEME`/`DWMAPI` shims for UXP Cairo 2D backend. | `m84-uxp-gdi-user-bridge.yml` |
| **M85** | **Networking, TLS, Audio & Shell/COM Bridge** | `WS2_32`/`IPHLPAPI`/`CRYPT32`/`WINMM`/`OLE32`/`SHELL32` wave closing remaining UXP startup gaps. | `m85-uxp-net-com-bridge.yml` |
| **M86** | **Native `paragon-browser` Staging & 2D Bring-Up** | Stage unbranded MPL-2.0 `paragon-browser` in `\APEX\BROWSER\` and qualify live local HTML/CSS/JS + HTTP/HTTPS over `virtio-net`. | `m86-paragon-browser-2d.yml` |
| **M87** | **`v0.5.7` Compatibility & Browser RC Gate** | WO 5 audit, WO 6 `xul.dll` crash-containment 0-leak soak, 3-VM BIOS/UEFI E2E, and `v0.5.7` release. | `m87-v057-browser-rc.yml` + `release-candidate.yml` |

## Downstream Horizon (`v0.5.8` & `v0.6.0`) & Earlier Completed Series

- **`v0.5.8` — Software OpenGL:** `opengl32.dll` / WGL -> Mesa Gallium `softpipe` PoC -> `llvmpipe` software rendering on 2D framebuffers.
- **`v0.6.0` — Virtualized 3D Graphics:** `virtio-gpu-gl` (Venus + Zink primary, VirGL secondary) strictly on **x86_64 Linux + KVM** hosts.
- **Additional Future Tracks:** `ext3` JBD journaling, NTFS read support, full-duplex audio, and PE32-on-AMD64 (`WoW64`) 32-bit compatibility ([`docs/PE32_ON_AMD64_COMPATIBILITY_PLAN.md`](PE32_ON_AMD64_COMPATIBILITY_PLAN.md)).
- **Completed Earlier Cycles:** `v0.5.3.1` (`M68.1`–`M68.4` Bootable Installer, OOBE & `/SOS`), `v0.5.3` (`M65`–`M68` NT Fundamentals Overhaul), `v0.5.2` (`M61`–`M64` Unified Storage, AHCI, NVMe, VirtIO-SCSI & UEFI GPT), `v0.5.1.1` (`M60`–`M60.5` Dual BIOS/UEFI), and `v0.5.1` (`M51`–`M59` Integrated Runtime, Networking, USB xHCI, Apps & `CMD.EXE`) — full details preserved in [`docs/HISTORY.md`](HISTORY.md).
- **Permanently Out of Scope:** `exFAT`, Universal Top Menu, Live KDE Store, Aurorae, KWin, X11, Wayland, D-Bus, systemd, SDDM, KWallet, Linux `.so` plugins, `Qt5Qml`/`Qt5Quick`/`Kirigami`, Ring 0 POSIX PTY, Chromium/Blink, Android / Termux / WHPX 3D hosts, 32-bit `.sys` drivers, Linux driver shims, and unverified bare-metal hardware guarantees.
