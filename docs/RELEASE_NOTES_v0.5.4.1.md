# Paragon OS v0.5.4.1 — Full Integrated Release ISO & 2D Compositing Performance

**Release:** Paragon OS v0.5.4.1 (AMD64 Developer Preview, Point Release over v0.5.4 — M74 + WO-M74.1)
**License:** MIT (Paragon OS kernel, shell, settings, telemetry, and theme tooling); isolated runtime plugins (`styles/breeze.dll`, `Qt5Svg.dll`, `breeze-icons`, Wine 10.0 selective DLLs) ship with full SPDX attribution and corresponding-source tarballs.

## Why v0.5.4.1 Exists

Frozen tag `v0.5.4` (`97da42c`) shipped a 16.86 MiB core-only ISO and 16 MiB disk template because `release-candidate.yml` omitted the runtime and UX staging directories (`--wine-dlls-dir`, `--tier2-dlls-dir`, `--qt-bundle-dir`, `--ux-bundle-dir`, `--breeze-icons-dir`). **v0.5.4.1** is the forward point release that remedies this packaging defect fail-closed without modifying frozen tag `v0.5.4`.

## Highlights

- **WO-M74.1 — Full Integrated Release ISO & 512 MiB Disk Template (`4527f90`, PR #46):**
  - Ships the complete integrated Paragon OS UX runtime in both `apex-os-v0.5.4.1-amd64.iso` (~51.0 MiB) and `apex-os-v0.5.4.1-disk-template.img` (512 MiB): Qt 5.15.2 (`Qt5Core`, `Qt5Gui`, `Qt5Widgets`, `Qt5Svg`, `qwindows.dll`), Wine 10.0 (`SHLWAPI.DLL`, `VERSION.DLL`), 15 Tier-2 DLLs, `styles/breeze.dll`, curated `breeze-icons`, `PARAGONSHELL.EXE`, 10 starter widget DLLs, `PARAGONSET.EXE`, and `PRGNMON.EXE` (384 `INSTALL.MAN`/`PARAGON.PKG` entries, 41.8 MiB).
  - Enforces fail-closed `m74-1-v054-1-v1` manifest validation (`--require-integrated`) in `tools/build_release_bundle.py` and `tools/m45_wo7/verify_wo7_repro.py`.
  - Publishes GPL/LGPL corresponding-source tarballs (`m48-wine-10.0-corresponding-source.tar.gz`, `m70-breeze-5.27.11-corresponding-source.tar.gz`, `CORRESPONDING-SOURCE-SHA256SUMS.txt`) alongside the release assets.
  - Verified bit-for-bit reproducible (WO7 Build 1 == Build 2) and proven with zero side-loading across BIOS IDE, UEFI AHCI, and UEFI NVMe 3-VM clean installs and ISO-detached OOBE -> `PARAGONSHELL.EXE` / `PARAGONSET.EXE` / `PRGNMON.EXE` launches.
- **M74 — 2D Compositing Performance (`d1c8bc0`, PR #45):**
  - Ring 0 64-bit integer SWAR compositor + `'Sw74'` dirty-rect coalescer (1.96x BGA / 3.19x virtio-gpu 2D speedup) and Ring 3 SSE2 + DPI-tiered atlas cache.
- **Runtime Stability Fixes (PR #46):**
  - Fixed `\APEX\<dll>` resolution priority for non-Qt processes (`base/ntos/mm/amd64/vmm64.c`), expanded worker TEB mapping to 8 KiB (`base/ntos/ke/amd64/arch64.c`), prevented duplicate widget directory scans from unloading active singleton plugins (`apps/paragonshell/paragonshell_main.cpp`), and hardened NVMe CQ polling for full 41.8 MiB installs (`drivers/storage/nvme.c`).

## Compatibility & ABI Contracts

- All 11 WO 5 DLL export contracts remain strictly append-only (`KERNEL32=234`, `USER32=172`, `GDI32=53`, `SHELL32=12`, `ADVAPI32=18`, `NTDLL=12`).
- Frozen tags `v0.5.3`, `v0.5.3.1`, and `v0.5.4` remain immutable.
