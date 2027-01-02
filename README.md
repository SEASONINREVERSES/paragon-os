# Paragon OS

**Paragon OS** is an independent, MIT-licensed 64-bit desktop operating system built from scratch to run Windows applications natively — not a Linux distribution. Its long-term goal is a clean, responsive, KDE Breeze-inspired desktop paired with direct Windows NT (`x86-64`) compatibility. Today at **`v0.5.4.3`**, Paragon OS is an early R&D virtual machine preview for QEMU with a graphical installer, first-boot setup, modular Qt 5 + Breeze desktop shell, settings app, and integrated Windows compatibility runtime.

![Paragon OS v0.5.4.3 Live Desktop — Frameless PARAGONSHELL.EXE with Breeze panel and SVG wallpaper](docs/assets/paragon-v054-desktop.png)

| Appearance Settings (`PARAGONSET.EXE`) | Graphical Installer (`v0.5.4.3` Setup) |
| :---: | :---: |
| ![Paragon OS Appearance Settings](docs/assets/paragon-v054-settings.png) | ![Paragon OS Graphical Installer](docs/assets/paragon-v054-installer.png) |

*Real, unedited 1024×768 / 800×600 QEMU screenshots captured directly from the published `v0.5.4.x` release images.*

## What Works Today vs. What's Not Ready Yet

| Area | Works Today (`v0.5.4.3`) | Not Ready Yet |
| :--- | :--- | :--- |
| **Install & First Boot** | Bootable hybrid BIOS & 64-bit UEFI installer ISO (52.8 MiB), 6-page graphical setup with interactive Step 3 BIOS/UEFI boot mode selection, `/SOS` verbose boot, first-boot OOBE wizard, and standalone installed-disk boot | Bare-metal PC installation (QEMU VM only today) |
| **Desktop & Themes** | Modular Breeze-styled desktop (`PARAGONSHELL.EXE`) with 4 live-switchable panel layouts, 10 widgets, `PARAGONSET.EXE` (6-tab appearance & wallpaper settings), offline theme importer, and `PRGNMON.EXE` system monitor | Kvantum SVG themes (`v0.5.5`), window snapping & auto-hide docks (`v0.5.5`), multi-monitor displays |
| **Windows Apps & Runtimes** | Integrated Qt 5.15.2, selective Wine 10.0 DLLs, 11 core Win32/NT DLLs, File Explorer, Task Manager, `CMD.EXE` (`.bat` scripting), `DISKPART.EXE`, and basic HTTP viewer | Full arbitrary Windows desktop software, 32-bit Windows (`WoW64`) apps, modern web browser (`v0.5.7`) |
| **Storage & USB** | SATA/AHCI, NVMe, VirtIO-SCSI, IDE, USB keyboard/mouse/tablet/flash drives, writable FAT32 (long filenames), `ext2`, and read-only CD-ROM | NTFS volumes, exFAT (permanently out of scope) |
| **Networking & Audio** | Live VM internet via RTL8139 Ethernet (DHCP, DNS, TCP/UDP) and AC'97 audio playback | VirtIO-Net (`v0.5.6`), Intel HD Audio (`v0.5.5`), Wi-Fi, microphone/recording |
| **Graphics & 3D** | Smooth 2D accelerated compositing (`800×600`, `1024×768`, `1280×720`) on VirtIO-GPU 2D, UEFI GOP, and BGA | Software OpenGL (`v0.5.8`), hardware 3D acceleration (`v0.6.0`, Linux KVM only) |

## Try It in 5 Minutes (`v0.5.4.3`)

Download the **52.8 MiB integrated ISO** (`apex-os-v0.5.4.3-amd64.iso`) and checksums (`apex-os-v0.5.4.3-SHA256SUMS.txt`) from **[Release `v0.5.4.3`](https://github.com/SEASONINREVERSES/paragon-os/releases/tag/v0.5.4.3)**.

### Linux (Ubuntu / Debian / Fedora / Arch)

```bash
# 1. Verify the download
sha256sum -c --ignore-missing apex-os-v0.5.4.3-SHA256SUMS.txt

# 2. Create a blank 512 MiB virtual disk and boot the graphical installer
qemu-img create -f raw paragon-disk.img 512M
qemu-system-x86_64 -machine pc -cpu qemu64 -m 1024 \
  -vga std -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -drive file=paragon-disk.img,format=raw,if=ide,index=0,media=disk \
  -drive file=apex-os-v0.5.4.3-amd64.iso,media=cdrom,if=ide,index=2,readonly=on \
  -boot d -serial stdio
```

Select **Install Paragon OS v0.5.4.3** at the GRUB menu, complete setup, shut down, and reboot **without** the `-drive ...iso` flag (`-boot c`) to run first-boot OOBE and launch the desktop.

### Windows 11 (Native QEMU)

Install [QEMU for Windows](https://qemu.weilnetz.de/w64/) (or `winget install SoftwareFreedomConservancy.QEMU`), then run in PowerShell or Command Prompt:

```powershell
qemu-img create -f raw paragon-disk.img 512M
qemu-system-x86_64 -machine pc -cpu qemu64 -m 1024 -accel whpx,kernel-irqchip=off `
  -vga std -netdev user,id=net0 -device rtl8139,netdev=net0 `
  -drive file=paragon-disk.img,format=raw,if=ide,index=0,media=disk `
  -drive file=apex-os-v0.5.4.3-amd64.iso,media=cdrom,if=ide,index=2,readonly=on `
  -boot d
```

*(If Windows Hypervisor Platform is disabled, replace `-accel whpx,kernel-irqchip=off` with `-accel tcg`. **Note:** Microsoft Hyper-V VMs are not yet supported because Paragon OS does not have VMBus drivers.)*

For UEFI OVMF commands, live ISO preview mode (`launch-apex-os.sh`), and full step-by-step instructions, see **[`docs/QUICKSTART.md`](docs/QUICKSTART.md)**.

### Building from Source (Ubuntu `x86_64` / WSL2)

Ubuntu `x86_64` (GNU Make `4.3+`) is the CI-qualified build host. On Windows 11, you can build inside **WSL2 Ubuntu 24.04** using the same commands (`wsl --install -d Ubuntu-24.04`, clone into the Linux filesystem under `~/`, then boot the resulting image with native Windows QEMU or WSLg):

```bash
sudo apt-get install -y make gcc-multilib gcc-mingw-w64-x86-64 nasm mtools \
  dosfstools e2fsprogs grub-pc-bin grub-efi-amd64-bin ovmf xorriso \
  qemu-system-x86 python3 python3-pil python3-yaml fonts-dejavu-core \
  adwaita-icon-theme zlib1g-dev curl gnupg gdisk

bash tools/fetch_m16_xxd.sh && bash tools/fetch_m27_utils.sh
make host-check && make all
bash tools/build_and_boot_amd64_gui.sh
```

## Documentation Map

- **[`docs/QUICKSTART.md`](docs/QUICKSTART.md)** — Step-by-step download, SHA-256 verification, Linux & Windows 11 QEMU setup, installer walkthrough, and live preview mode (`v0.5.4.3`)
- **[`docs/PARAGON_OS_MANUAL.md`](docs/PARAGON_OS_MANUAL.md)** — Complete Operating & Developer Manual (overview, system requirements, desktop, CLI, debugging native Windows PE64 apps)
- **[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)** — Deep technical architecture (AMD64 kernel, NT memory/executive/SEH internals, 11 locked Win32/NT DLLs, SWAR compositor, storage & boot)
- **[`docs/STATUS.md`](docs/STATUS.md)** — Detailed component maturity, WO 5 export contracts (`791` exports), and qualification matrix (`v0.5.4.3`)
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Completed milestones (`M51`–`M74.5`) and locked `v0.5.5`–`v0.5.7` (`M75`–`M87`) + `v0.5.8`/`v0.6.0` roadmap
- **[`docs/DOCS_INDEX.md`](docs/DOCS_INDEX.md)** — Full index of release notes (`v0.5.4.3`, `v0.5.4.2`, `v0.5.4.1`, `v0.5.4`, `v0.5.3.1`...), design specs, CI/release policies, and historical logs

## Licensing & Provenance

Original Paragon OS code (kernel, desktop shell, settings, telemetry, and native tools) is licensed under the **MIT License** ([`LICENSE`](LICENSE)). Isolated third-party runtime components — GNU GRUB `2.14` (`GPL-3.0-or-later`), ReactOS `null.c` (`GPL-2.0-or-later`), upstream Wine `10.0` selective DLLs (`LGPL-2.1-or-later`), ICU-free Qt `5.15.2` (`LGPL-3.0-only`), and isolated KDE `breeze.dll` / `breeze-icons` — are strictly separated from MIT code, tracked in [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md), and accompanied by reproducible corresponding-source tarballs on every GitHub Release.
