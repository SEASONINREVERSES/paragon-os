# Paragon OS `v0.5.4.2` — Quick Start Guide

This guide walks you through downloading, verifying, installing, and running **[Paragon OS `v0.5.4.2` (AMD64)](https://github.com/SEASONINREVERSES/paragon-os/releases/tag/v0.5.4.2)** in QEMU. For the full operating and developer manual (system requirements, `DISKPART.EXE`, `CMD.EXE`, diagnostics, and Windows PE64 debugging), see [`docs/PARAGON_OS_MANUAL.md`](PARAGON_OS_MANUAL.md).

> **Scope note:** Paragon OS `v0.5.4.2` is an early R&D virtual machine preview qualified for **QEMU (`qemu-system-x86_64`)** on Legacy BIOS (`-machine pc`) and 64-bit UEFI OVMF (`-machine q35`) — **not** a bare-metal PC OS. It runs a single-user local session with 2D-only display backends (`virtio-gpu` 2D / UEFI GOP / BGA) and playback-only AC'97 audio.

## 1. What to Download (`v0.5.4.2`)

Visit **[Release `v0.5.4.2`](https://github.com/SEASONINREVERSES/paragon-os/releases/tag/v0.5.4.2)** and choose one of two ways to run Paragon OS:

- **Option A — Full Clean Install (Recommended):** Download `apex-os-v0.5.4.2-amd64.iso` (**51.0 MiB** full integrated installer ISO) and `apex-os-v0.5.4.2-SHA256SUMS.txt`.
- **Option B — Pre-Built Live Preview Bundle:** Download `apex-os-v0.5.4.2-amd64.tar.gz` (Linux) or `apex-os-v0.5.4.2-amd64.zip` (Windows) together with `apex-os-v0.5.4.2-SHA256SUMS.txt`. Each archive includes the 51.0 MiB ISO, the pre-staged **512 MiB** integrated disk template (`apex-os-v0.5.4.2-disk-template.img`), and the `launch-apex-os.sh` / `launch-apex-os.bat` convenience launchers.

*(GPL/LGPL corresponding-source tarballs for Wine 10.0 and Breeze 5.27.11 are also attached to the release for license compliance; you do not need them to run the OS.)*

## 2. Install Prerequisites (Linux `x86_64` — CI-Qualified Host)

Install QEMU and optional UEFI OVMF firmware:

- **Ubuntu / Debian:** `sudo apt install qemu-system-x86 ovmf`
- **Fedora:** `sudo dnf install qemu-system-x86 edk2-ovmf`
- **Arch Linux:** `sudo pacman -S qemu-system-x86 edk2-ovmf`

## 3. Clean Install Walkthrough (Download → Verify → Install → OOBE → Desktop)

### Step 1: Verify the SHA-256 Checksum

```bash
sha256sum -c --ignore-missing apex-os-v0.5.4.2-SHA256SUMS.txt
```

Confirm `apex-os-v0.5.4.2-amd64.iso: OK`.

### Step 2: Create a Disposable 512 MiB Virtual Disk & Boot the Installer

**Legacy BIOS (`-machine pc`, simplest):**
```bash
qemu-img create -f raw paragon-disk.img 512M
qemu-system-x86_64 -machine pc -cpu qemu64 -m 1024 \
  -vga std -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -drive file=paragon-disk.img,format=raw,if=ide,index=0,media=disk \
  -drive file=apex-os-v0.5.4.2-amd64.iso,media=cdrom,if=ide,index=2,readonly=on \
  -boot d -serial stdio
```

**64-bit UEFI OVMF (`-machine q35` + VirtIO-GPU 2D + SATA/AHCI):**
```bash
qemu-img create -f raw paragon-uefi.img 512M
qemu-system-x86_64 -machine q35 -cpu qemu64 -m 1024 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE.fd \
  -vga none -device virtio-gpu-pci \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -drive file=paragon-uefi.img,format=raw,if=none,id=hd0 \
  -device ide-hd,drive=hd0,bus=ide.0 \
  -drive file=apex-os-v0.5.4.2-amd64.iso,media=cdrom,if=none,id=cd0,readonly=on \
  -device ide-cd,drive=cd0,bus=ide.1 \
  -boot d -serial stdio
```

### Step 3: Complete the 6-Page Graphical Installer

1. At the GRUB menu, press **`i`** (**Install Paragon OS v0.5.4.2 (Graphical Installer)**).
2. Walk through the 6 setup pages (Welcome → Target Disk → Boot Mode → Confirm Wipe → Installing → Complete). Pressing `Esc` before confirmation cancels with zero disk writes.
3. Click **Shutdown** once installation reports verified and complete.

### Step 4: Detach the ISO, Complete OOBE & Launch the Desktop

Boot directly from your installed virtual disk (**without** the ISO attached):

```bash
qemu-system-x86_64 -machine pc -cpu qemu64 -m 1024 \
  -vga std -netdev user,id=net0 -device rtl8139,netdev=net0 \
  -drive file=paragon-disk.img,format=raw,if=ide,index=0,media=disk \
  -boot c -serial stdio
```

1. On first boot, **`OOBE.EXE`** walks you through hostname/username, display resolution, and your **Desktop Style & Layout Preset** (`BreezeLight` / `BreezeDark` and `windows-traditional`, `top-bar-dock`, `gnome2-split`, or `unity-style`).
2. When OOBE finishes, Paragon OS automatically launches **`PARAGONSHELL.EXE`** with Breeze styling, 10 panel widgets, and bundled SVG wallpapers.
3. Open **`PARAGONSET.EXE`** to customize colors, style, decorations, icons, cursors, wallpapers, and panels, or **`PRGNMON.EXE`** to inspect live kernel telemetry and memory stats.
4. On subsequent cold reboots, OOBE is skipped automatically and your settings persist in `SYSTEM.HIV`.

## 4. Running on Windows 11 (Convenience Guide)

Ubuntu `x86_64` is the sole CI-qualified host tier, but you can easily try Paragon OS `v0.5.4.2` on Windows 11 using native **QEMU for Windows**:

1. Install QEMU for Windows from [qemu.weilnetz.de/w64](https://qemu.weilnetz.de/w64/) or run `winget install SoftwareFreedomConservancy.QEMU`, then add `C:\Program Files\qemu` to your `PATH`.
2. Verify the ISO checksum in PowerShell:
   ```powershell
   Get-FileHash .\apex-os-v0.5.4.2-amd64.iso -Algorithm SHA256
   ```
   Compare the hash against `apex-os-v0.5.4.2-SHA256SUMS.txt`.
3. Create a 512 MiB disk and boot the installer (hardware-accelerated via Windows Hypervisor Platform):
   ```powershell
   qemu-img create -f raw paragon-disk.img 512M
   qemu-system-x86_64 -machine pc -cpu qemu64 -m 1024 -accel whpx,kernel-irqchip=off `
     -vga std -netdev user,id=net0 -device rtl8139,netdev=net0 `
     -drive file=paragon-disk.img,format=raw,if=ide,index=0,media=disk `
     -drive file=apex-os-v0.5.4.2-amd64.iso,media=cdrom,if=ide,index=2,readonly=on `
     -boot d
   ```
   *(If WHPX is unavailable on your PC, replace `-accel whpx,kernel-irqchip=off` with `-accel tcg`.)*
4. After installation completes and shuts down, boot the installed disk without the ISO:
   ```powershell
   qemu-system-x86_64 -machine pc -cpu qemu64 -m 1024 -accel whpx,kernel-irqchip=off `
     -vga std -netdev user,id=net0 -device rtl8139,netdev=net0 `
     -drive file=paragon-disk.img,format=raw,if=ide,index=0,media=disk `
     -boot c
   ```

> **Hyper-V Notice:** Running Paragon OS inside a **Microsoft Hyper-V VM** is **not yet supported** because Paragon OS does not include Hyper-V VMBus storage/network/display drivers. Use native QEMU for Windows as shown above.

### Building from Source on Windows 11 via WSL2

To compile Paragon OS from source on Windows 11, install **WSL2 Ubuntu 24.04** (`wsl --install -d Ubuntu-24.04`), clone the repository inside the Linux filesystem (e.g., `~/paragon-os`, not `/mnt/c/`), and follow the Ubuntu `x86_64` build instructions in [`../README.md`](../README.md). Note that Ubuntu `x86_64` remains the sole CI-qualified host tier.

## 5. Alternative: Non-Destructive Live Preview Bundle (`launch-apex-os.sh`)

If you downloaded `apex-os-v0.5.4.2-amd64.tar.gz` or `.zip`:

```bash
sha256sum -c --ignore-missing apex-os-v0.5.4.2-SHA256SUMS.txt
tar -xzf apex-os-v0.5.4.2-amd64.tar.gz
cd apex-os-v0.5.4.2-amd64
sha256sum -c SHA256SUMS
./launch-apex-os.sh
```

On first launch, `launch-apex-os.sh` (default **512 MiB** RAM) copies the pristine **512 MiB** `apex-os-v0.5.4.2-disk-template.img` to a separate writable `apex-os-work.img` without modifying the template and boots directly into the frameless Breeze **`PARAGONSHELL.EXE`** live desktop (use `Alt+F4` to exit the shell cleanly; bare `Esc` is ignored). Useful options (`./launch-apex-os.sh --help`):

- `--work-disk PATH` — Custom writable working disk path.
- `--memory SIZE` — Guest RAM (recommended: `1024M`).
- `--headless` / `--serial-log PATH` — Serial-only boot or COM1 log mirror.
- `--reset-disk --force` — Recreate `apex-os-work.img` cleanly from the pristine 512 MiB template (back up first with `cp -p apex-os-work.img apex-os-work.img.bak`).

## 6. Diagnostic Shell & Display Options

- **GRUB 2.14 Hotkeys (5-second timeout):** Press **`r`** (Start Paragon OS Live Desktop / Installed System), **`i`** (Install Paragon OS to Disk — Graphical Installer), **`d`** (Diagnostic Serial Shell `apex64-krnl>`), or **`s`** (Verbose Boot `/SOS` with `\APEX\NTBTLOG.TXT` logging).
- **Resolution & Video Backends:** Append `apex_res=1024x768` or `apex_res=1280x720` to the GRUB command line (or run `APEXCTL DISPLAY 1024 768` in `CMD.EXE`) on BGA (`-vga std`) or PCI VirtIO-GPU 2D (`-vga none -device virtio-gpu-pci`).

See [`TROUBLESHOOTING.md`](TROUBLESHOOTING.md) and [`PARAGON_OS_MANUAL.md`](PARAGON_OS_MANUAL.md) for troubleshooting and developer commands.
