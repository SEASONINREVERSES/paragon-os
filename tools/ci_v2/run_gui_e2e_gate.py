#!/usr/bin/env python3
r"""
Paragon CI v2 — Real-GUI Interactive E2E Gate & Human-Eyes Proof Bundle (WO-M74.5).

Boots the EXACT unmodified shipping ISO (zero test flags, zero CLI overrides,
zero --ci-esc-exit bypasses) under two real-world hardware profiles:
  - limbo-512m-std:    -machine pc -cpu qemu64 -m 512M -vga std (PS/2 mouse, TCG)
  - uefi-1024m-virtio: -machine q35 + OVMF UEFI -m 1024M -device virtio-gpu-pci + usb-tablet (TCG)

Drives the OS strictly via QMP keyboard + mouse input and enforces ALL FIVE
pixel & behavioral invariants:
  1. Zero-Trail Cursor Pixel Integrity (diagonal PS/2/tablet sweep diff)
  2. Zero Legacy v0.4 APEX Leak & Zero Dark-Navy Cutout (continuous frame sampling)
  3. Real Start-Menu Click-Through to PARAGONSET.EXE + Clean Close Repaint
  4. Live Panel Layout Switching (Windows Traditional -> Top Bar + Floating Dock -> back)
  5. Full GRUB & Installer Matrix (Verbose Boot / SOS + Step 3 boot-mode UI + dual reboot)

Layer 3 Proof Bundle:
  Always encodes sampled frames into proof_<profile>.mp4 + contact_sheet_<profile>.png
  and writes gui_e2e_report_<profile>.json even when invariants fail (Red-First proof).
"""
from __future__ import annotations

import argparse
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from PIL import Image, ImageDraw

SCRIPT_DIR = Path(__file__).resolve().parent
TOOLS_DIR = SCRIPT_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import run_m28_qmp as m28  # noqa: E402


# ---------------------------------------------------------------------------
# Pure pixel-analysis functions (unit-tested via --self-test)
# ---------------------------------------------------------------------------

def pixel_lum(r: int, g: int, b: int) -> int:
    return (r * 77 + g * 150 + b * 29) >> 8


def detect_cursor_trails(
    w: int, h: int, rgb_before: bytes, rgb_after: bytes,
    sweep_points: list[tuple[int, int]],
    exclude_boxes: list[tuple[int, int, int, int]],
    radius: int = 24,
) -> dict[str, object]:
    """Detect residual dark squares / cursor trails along a mouse sweep path."""
    dark_trail_px = 0
    changed_px = 0
    checked_px = 0
    seen: set[tuple[int, int]] = set()

    def in_excluded(x: int, y: int) -> bool:
        for bx0, by0, bx1, by1 in exclude_boxes:
            if bx0 <= x < bx1 and by0 <= y < by1:
                return True
        return False

    # Sample corridors along segments connecting consecutive sweep points
    for idx in range(len(sweep_points) - 1):
        x0, y0 = sweep_points[idx]
        x1, y1 = sweep_points[idx + 1]
        steps = max(abs(x1 - x0), abs(y1 - y0), 1)
        for s in range(0, steps + 1, 4):
            cx = x0 + (x1 - x0) * s // steps
            cy = y0 + (y1 - y0) * s // steps
            for dy in range(-radius, radius + 1, 2):
                py = cy + dy
                if py < 0 or py >= h:
                    continue
                row_off = py * w * 3
                for dx in range(-radius, radius + 1, 2):
                    px = cx + dx
                    if px < 0 or px >= w or in_excluded(px, py):
                        continue
                    key = (px, py)
                    if key in seen:
                        continue
                    seen.add(key)
                    checked_px += 1
                    o = row_off + px * 3
                    ra, ga, ba = rgb_before[o], rgb_before[o + 1], rgb_before[o + 2]
                    rb, gb, bb = rgb_after[o], rgb_after[o + 1], rgb_after[o + 2]
                    diff = abs(ra - rb) + abs(ga - gb) + abs(ba - bb)
                    if diff >= 36:
                        changed_px += 1
                        la = pixel_lum(ra, ga, ba)
                        lb = pixel_lum(rb, gb, bb)
                        if (la - lb) >= 28 or (rb < 16 and gb < 16 and bb < 16 and la >= 32):
                            dark_trail_px += 1

    passed = dark_trail_px <= 12 and changed_px <= 120
    return {
        "pass": passed,
        "checked_px": checked_px,
        "changed_px": changed_px,
        "dark_trail_px": dark_trail_px,
    }


def detect_legacy_apex_or_cutout(w: int, h: int, rgb: bytes) -> dict[str, object]:
    """Detect legacy v0.4 APEX desktop (dark navy #0F172A backdrop / APEX taskbar) or cutouts."""
    # 1. Check bottom-left legacy APEX taskbar signature:
    # Legacy taskbar is y=[h-30..h), dark navy/slate background with blue-gradient APEX button at x=[4..80].
    # Paragon Breeze light panel has high luminance (>180); Breeze dark panel is charcoal #232629 (r~35,g~38,b~41),
    # whereas legacy v0.4 APEX wallpaper/backdrop is deep navy #0F172A (r~15,g~23,b~42) with grid lines.
    navy_total = 0
    sample_total = 0
    for y in range(40, h - 50, 4):
        row_off = y * w * 3
        for x in range(40, w - 40, 4):
            o = row_off + x * 3
            r, g, b = rgb[o], rgb[o + 1], rgb[o + 2]
            sample_total += 1
            if abs(r - 0x0F) <= 6 and abs(g - 0x17) <= 6 and abs(b - 0x2A) <= 8:
                navy_total += 1
    navy_ratio = round(navy_total / max(sample_total, 1), 4)

    # 2. Check legacy top-left desktop shortcut icon column (x=36..64, y=20..44 blue icon square over navy)
    icon_blue = 0
    icon_navy = 0
    for y in range(18, 46, 2):
        row_off = y * w * 3
        for x in range(36, 66, 2):
            o = row_off + x * 3
            r, g, b = rgb[o], rgb[o + 1], rgb[o + 2]
            if b > 140 and r < 90 and g < 140:
                icon_blue += 1
            if abs(r - 0x0F) <= 8 and abs(g - 0x17) <= 8 and abs(b - 0x2A) <= 10:
                icon_navy += 1
    # Check bottom-left legacy APEX button border (bright blue #2563EB..#3B82F6 at x=4..80, y=h-25..h-5)
    legacy_tb_blue = 0
    for y in range(max(0, h - 26), max(0, h - 4), 2):
        row_off = y * w * 3
        for x in range(6, min(w, 78), 2):
            o = row_off + x * 3
            r, g, b = rgb[o], rgb[o + 1], rgb[o + 2]
            if b >= 160 and r <= 65 and g <= 125:
                legacy_tb_blue += 1

    # 3. Check for localized dark-navy cutout block (>= 48x48 solid #0F172A region)
    cutout_blocks = 0
    for by in range(48, h - 96, 48):
        for bx in range(48, w - 96, 48):
            block_navy = 0
            block_pts = 0
            for y in range(by, by + 48, 4):
                row_off = y * w * 3
                for x in range(bx, bx + 48, 4):
                    o = row_off + x * 3
                    r, g, b = rgb[o], rgb[o + 1], rgb[o + 2]
                    block_pts += 1
                    if abs(r - 0x0F) <= 5 and abs(g - 0x17) <= 5 and abs(b - 0x2A) <= 7:
                        block_navy += 1
            if block_pts > 0 and (block_navy / block_pts) >= 0.85:
                cutout_blocks += 1

    legacy_apex_detected = (navy_ratio >= 0.25 and (legacy_tb_blue >= 80 or icon_blue >= 40))
    cutout_detected = (cutout_blocks >= 2)
    return {
        "legacy_apex_detected": legacy_apex_detected,
        "cutout_detected": cutout_detected,
        "navy_ratio": navy_ratio,
        "cutout_blocks": cutout_blocks,
        "legacy_tb_blue": legacy_tb_blue,
        "icon_blue": icon_blue,
    }


def analyze_text_strokes(
    w: int, h: int, rgb: bytes, x0: int, y0: int, x1: int, y1: int,
    lum_thresh: int = 30, min_row_transitions: int = 6,
) -> dict[str, int]:
    x0 = max(0, min(w - 1, x0))
    x1 = max(x0 + 1, min(w, x1))
    y0 = max(0, min(h - 1, y0))
    y1 = max(y0 + 1, min(h, y1))
    text_rows = 0
    total_transitions = 0
    max_row_span_px = 0
    for y in range(y0, y1):
        row_off = y * w * 3
        prev_lum = -1
        row_trans = 0
        first_tx = -1
        last_tx = -1
        for x in range(x0, x1):
            o = row_off + x * 3
            lum = pixel_lum(rgb[o], rgb[o + 1], rgb[o + 2])
            if prev_lum >= 0 and abs(lum - prev_lum) >= lum_thresh:
                row_trans += 1
                if first_tx < 0:
                    first_tx = x
                last_tx = x
            prev_lum = lum
        if row_trans >= min_row_transitions:
            text_rows += 1
            total_transitions += row_trans
            if first_tx >= 0 and (last_tx - first_tx) > max_row_span_px:
                max_row_span_px = last_tx - first_tx
    return {
        "text_rows": text_rows,
        "total_transitions": total_transitions,
        "max_row_span_px": max_row_span_px,
    }


def count_region_diff(
    w: int, h: int, rgb_a: bytes, rgb_b: bytes,
    x0: int, y0: int, x1: int, y1: int, thresh: int = 36,
) -> int:
    x0 = max(0, min(w - 1, x0))
    x1 = max(x0 + 1, min(w, x1))
    y0 = max(0, min(h - 1, y0))
    y1 = max(y0 + 1, min(h, y1))
    changed = 0
    for y in range(y0, y1, 2):
        row_off = y * w * 3
        for x in range(x0, x1, 2):
            o = row_off + x * 3
            if (abs(rgb_a[o] - rgb_b[o]) + abs(rgb_a[o + 1] - rgb_b[o + 1]) + abs(rgb_a[o + 2] - rgb_b[o + 2])) >= thresh:
                changed += 1
    return changed


def is_pitch_black(w: int, h: int, rgb: bytes) -> bool:
    nonblack = 0
    total = 0
    for y in range(0, h, 4):
        row_off = y * w * 3
        for x in range(0, w, 4):
            o = row_off + x * 3
            total += 1
            if rgb[o] > 8 or rgb[o + 1] > 8 or rgb[o + 2] > 8:
                nonblack += 1
    return (nonblack / max(total, 1)) < 0.01


# ---------------------------------------------------------------------------
# Proof Bundle Generator (Layer 3: MP4 + Labeled Contact-Sheet PNG)
# ---------------------------------------------------------------------------

def build_proof_bundle(frames: list[tuple[str, Path]], out_dir: Path, profile: str) -> dict[str, str]:
    png_dir = out_dir / "proof_pngs"
    png_dir.mkdir(parents=True, exist_ok=True)
    labeled_pngs: list[tuple[str, Path]] = []

    for idx, (label, ppm_path) in enumerate(frames):
        if not ppm_path.is_file():
            continue
        im = Image.open(ppm_path).convert("RGB")
        # Normalize to 800x600 for uniform MP4 encoding
        if im.size != (800, 600):
            im_vid = im.resize((800, 600), Image.Resampling.BILINEAR)
        else:
            im_vid = im.copy()
        draw = ImageDraw.Draw(im_vid)
        draw.rectangle([(0, 0), (800, 22)], fill=(15, 23, 42))
        draw.text((8, 5), f"[{profile}] #{idx:02d} {label}", fill=(248, 250, 252))
        out_png = png_dir / f"frame_{idx:04d}.png"
        im_vid.save(out_png)
        labeled_pngs.append((label, out_png))

    # Build contact sheet PNG (4 columns)
    contact_path = out_dir / f"contact_sheet_{profile}.png"
    if labeled_pngs:
        cols = 4
        tw, th = 320, 240
        rows = (len(labeled_pngs) + cols - 1) // cols
        sheet = Image.new("RGB", (cols * tw, rows * th), (15, 23, 42))
        for i, (_, p) in enumerate(labeled_pngs):
            thumb = Image.open(p).resize((tw, th), Image.Resampling.BILINEAR)
            sheet.paste(thumb, ((i % cols) * tw, (i // cols) * th))
        sheet.save(contact_path)

    # Encode MP4 proof video via ffmpeg (1.5 fps so every state transition is clearly inspectable)
    mp4_path = out_dir / f"proof_{profile}.mp4"
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg and labeled_pngs:
        cmd = [
            ffmpeg, "-y", "-framerate", "1.5",
            "-i", str(png_dir / "frame_%04d.png"),
            "-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart",
            str(mp4_path),
        ]
        subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)

    return {
        "frame_count": str(len(labeled_pngs)),
        "contact_sheet": str(contact_path) if contact_path.is_file() else "",
        "mp4": str(mp4_path) if mp4_path.is_file() else "",
    }


# ---------------------------------------------------------------------------
# QEMU Session Wrapper (Exact Unmodified Hardware Profiles)
# ---------------------------------------------------------------------------

def find_ovmf_code() -> Path | None:
    for cand in (
        Path("/usr/share/OVMF/OVMF_CODE_4M.fd"),
        Path("/usr/share/OVMF/OVMF_CODE.fd"),
        Path("/usr/share/ovmf/OVMF.fd"),
        Path("/usr/share/qemu/OVMF.fd"),
    ):
        if cand.is_file():
            return cand
    return None


def find_ovmf_vars() -> Path | None:
    for cand in (
        Path("/usr/share/OVMF/OVMF_VARS_4M.fd"),
        Path("/usr/share/OVMF/OVMF_VARS.fd"),
    ):
        if cand.is_file():
            return cand
    return None


class GuiE2ESession:
    def __init__(
        self,
        qemu_bin: str,
        profile: str,
        iso_path: Path | None,
        disk_path: Path,
        log_path: Path,
        tag: str,
        boot_order: str = "d",
    ) -> None:
        self.qemu_bin = qemu_bin
        self.profile = profile
        self.iso_path = iso_path
        self.disk_path = disk_path
        self.log_path = log_path
        self.tag = tag
        self.boot_order = boot_order
        self.sock_dir = tempfile.mkdtemp(prefix=f"paragon_ci2_{tag}_")
        self.qmp_sock = os.path.join(self.sock_dir, "qmp.sock")
        self.proc: subprocess.Popen | None = None
        self.qmp: m28.QmpClient | None = None
        self.mouse: m28.MouseDriver | None = None
        self.rx_q: queue.Queue = queue.Queue()
        self.log_chunks: list[str] = []
        self.log_f = None

    def _build_cmd(self) -> list[str]:
        cmd = [self.qemu_bin, "-display", "none", "-accel", "tcg"]
        if self.profile == "limbo-512m-std":
            cmd += [
                "-machine", "pc",
                "-cpu", "qemu64",
                "-m", "512M",
                "-vga", "std",
                "-drive", f"file={self.disk_path},format=raw,if=ide,index=0,media=disk",
            ]
            if self.iso_path is not None:
                cmd += ["-drive", f"file={self.iso_path},media=cdrom,if=ide,index=2,readonly=on"]
            cmd += ["-boot", self.boot_order]
        elif self.profile == "uefi-1024m-virtio":
            ovmf_code = find_ovmf_code()
            ovmf_vars = find_ovmf_vars()
            if ovmf_code is None:
                raise RuntimeError("OVMF firmware not found for uefi-1024m-virtio profile")
            cmd += [
                "-machine", "q35",
                "-cpu", "qemu64",
                "-m", "1024M",
                "-vga", "none",
                "-device", "virtio-gpu-pci,xres=1024,yres=768",
                "-device", "qemu-xhci",
                "-device", "usb-tablet",
                "-drive", f"if=pflash,format=raw,readonly=on,file={ovmf_code}",
            ]
            if ovmf_vars is not None:
                vars_copy = Path(self.sock_dir) / "OVMF_VARS.fd"
                shutil.copy2(ovmf_vars, vars_copy)
                cmd += ["-drive", f"if=pflash,format=raw,file={vars_copy}"]
            cmd += [
                "-device", "ich9-ahci,id=ahci",
                "-drive", f"id=hd0,file={self.disk_path},format=raw,if=none",
                "-device", "ide-hd,drive=hd0,bus=ahci.0",
            ]
            if self.iso_path is not None:
                cmd += [
                    "-drive", f"id=cd0,file={self.iso_path},format=raw,readonly=on,if=none",
                    "-device", "ide-cd,drive=cd0,bus=ahci.1",
                ]
        else:
            raise ValueError(f"Unsupported profile: {self.profile}")

        cmd += [
            "-qmp", f"unix:{self.qmp_sock},server,nowait",
            "-serial", "stdio",
            "-no-reboot",
        ]
        return cmd

    def start(self) -> None:
        self.log_f = open(self.log_path, "w", encoding="utf-8", errors="replace")
        cmd = self._build_cmd()
        self.proc = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        t = threading.Thread(target=self._reader, daemon=True)
        t.start()
        deadline = time.time() + 20.0
        while time.time() < deadline:
            if os.path.exists(self.qmp_sock):
                try:
                    self.qmp = m28.QmpClient(self.qmp_sock)
                    self.mouse = m28.MouseDriver(self.qmp, 400, 300)
                    return
                except OSError:
                    pass
            time.sleep(0.1)
        raise RuntimeError(f"[{self.tag}] Timed out waiting for QMP socket")

    def _reader(self) -> None:
        assert self.proc and self.proc.stdout
        while True:
            chunk = self.proc.stdout.read(256)
            if not chunk:
                break
            text = chunk.decode("utf-8", errors="replace")
            self.log_chunks.append(text)
            if self.log_f:
                self.log_f.write(text)
                self.log_f.flush()
            self.rx_q.put(text)

    def full_log(self) -> str:
        return "".join(self.log_chunks)

    def is_alive(self) -> bool:
        return self.proc is not None and self.proc.poll() is None

    def wait_for(self, needle: str, timeout: float = 60.0, start_offset: int = 0) -> bool:
        deadline = time.time() + timeout
        while time.time() < deadline:
            if needle in self.full_log()[start_offset:]:
                return True
            if not self.is_alive():
                return needle in self.full_log()[start_offset:]
            try:
                self.rx_q.get(timeout=0.2)
            except queue.Empty:
                pass
        return needle in self.full_log()[start_offset:]

    def screendump(self, ppm_path: Path) -> tuple[int, int, bytes]:
        assert self.qmp
        raw = self.qmp.screendump(str(ppm_path))
        return m28.parse_ppm_p6(raw)

    def tap_key(self, qcode: str, delay: float = 0.08) -> None:
        assert self.qmp
        self.qmp.tap_key(qcode, delay=delay)

    def send_chord(self, keys: list[str]) -> None:
        assert self.qmp
        ev_down = [{"type": "key", "data": {"down": True, "key": {"type": "qcode", "data": k}}} for k in keys]
        ev_up = [{"type": "key", "data": {"down": False, "key": {"type": "qcode", "data": k}}} for k in reversed(keys)]
        self.qmp.execute("input-send-event", {"events": ev_down})
        time.sleep(0.06)
        self.qmp.execute("input-send-event", {"events": ev_up})
        time.sleep(0.08)

    def move_mouse(self, tx: int, ty: int, screen_w: int, screen_h: int) -> None:
        assert self.qmp and self.mouse
        if self.profile == "uefi-1024m-virtio":
            # Send a 2-step interpolated abs move so Qt5 QMenu receives Enter + MouseMove
            for frac in (0.5, 1.0):
                ix = int(self.mouse.x + (tx - self.mouse.x) * frac)
                iy = int(self.mouse.y + (ty - self.mouse.y) * frac)
                ax = max(0, min(32767, int(ix * 32767 / max(screen_w - 1, 1))))
                ay = max(0, min(32767, int(iy * 32767 / max(screen_h - 1, 1))))
                self.qmp.execute("input-send-event", {"events": [
                    {"type": "abs", "data": {"axis": "x", "value": ax}},
                    {"type": "abs", "data": {"axis": "y", "value": ay}},
                ]})
                time.sleep(0.05)
            self.mouse.x, self.mouse.y = tx, ty
        else:
            self.mouse.move_to(tx, ty)
            time.sleep(0.08)

    def click_mouse(self, tx: int, ty: int, screen_w: int, screen_h: int) -> None:
        assert self.qmp
        self.move_mouse(tx, ty, screen_w, screen_h)
        self.qmp.execute("input-send-event", {"events": [
            {"type": "btn", "data": {"down": True, "button": "left"}}
        ]})
        time.sleep(0.08)
        self.qmp.execute("input-send-event", {"events": [
            {"type": "btn", "data": {"down": False, "button": "left"}}
        ]})
        time.sleep(0.12)

    def close(self) -> int:
        rc = -1
        if self.qmp:
            try:
                self.qmp.close()
            except Exception:
                pass
        if self.proc:
            if self.proc.poll() is None:
                self.proc.terminate()
                try:
                    rc = self.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    self.proc.kill()
                    rc = self.proc.wait()
            else:
                rc = self.proc.returncode
        if self.log_f:
            self.log_f.close()
        shutil.rmtree(self.sock_dir, ignore_errors=True)
        return rc


# ---------------------------------------------------------------------------
# Full 5-Invariant E2E Driver
# ---------------------------------------------------------------------------

def run_profile(
    profile: str,
    iso_path: Path,
    disk_template: Path,
    out_dir: Path,
    qemu_bin: str,
    timeout: int,
) -> dict[str, object]:
    out_dir.mkdir(parents=True, exist_ok=True)
    frames_dir = out_dir / "frames"
    frames_dir.mkdir(parents=True, exist_ok=True)
    frames: list[tuple[str, Path]] = []

    def snap(sess: GuiE2ESession, label: str) -> tuple[int, int, bytes, Path]:
        idx = len(frames)
        p = frames_dir / f"{idx:03d}_{label}.ppm"
        w, h, rgb = sess.screendump(p)
        frames.append((label, p))
        return w, h, rgb, p

    report: dict[str, object] = {
        "profile": profile,
        "invariants": {
            "inv1_cursor_trails": {"pass": False, "reason": "not run"},
            "inv2_zero_legacy_apex_leak": {"pass": False, "reason": "not run"},
            "inv3_start_menu_paragonset": {"pass": False, "reason": "not run"},
            "inv4_live_panel_layout_switch": {"pass": False, "reason": "not run"},
            "inv5_grub_sos_and_installer": {"pass": False, "reason": "not run"},
        },
        "overall_pass": False,
    }

    # -----------------------------------------------------------------------
    # BOOT A: Exact unmodified ISO + pre-built 512 MiB disk (Invariants 1..4)
    # -----------------------------------------------------------------------
    live_disk = out_dir / f"live_{profile}.img"
    shutil.copy2(disk_template, live_disk)
    sess_a = GuiE2ESession(qemu_bin, profile, iso_path, live_disk, out_dir / f"boot_a_{profile}.log", f"{profile}_a", boot_order="d")
    legacy_boot_leaks: list[dict[str, object]] = []
    try:
        sess_a.start()
        # Sample frames continuously from boot splash through PARAGONSHELL READY (Invariant 2)
        deadline = time.time() + float(timeout)
        ready = False
        boot_samples = 0
        while time.time() < deadline:
            if "[PARAGONSHELL] READY " in sess_a.full_log():
                ready = True
                break
            if not sess_a.is_alive():
                break
            if boot_samples < 14:
                try:
                    w, h, rgb, _ = snap(sess_a, f"boot_sample_{boot_samples:02d}")
                    chk = detect_legacy_apex_or_cutout(w, h, rgb)
                    if chk["legacy_apex_detected"]:
                        legacy_boot_leaks.append({"sample": boot_samples, **chk})
                    boot_samples += 1
                except Exception:
                    pass
            time.sleep(1.5)

        if not ready:
            report["invariants"]["inv2_zero_legacy_apex_leak"] = {
                "pass": False,
                "reason": "PARAGONSHELL.EXE never reached READY on unmodified live boot",
                "boot_leaks": legacy_boot_leaks,
            }
        else:
            time.sleep(2.0)
            w, h, rgb_idle, _ = snap(sess_a, "desktop_idle")
            idle_chk = detect_legacy_apex_or_cutout(w, h, rgb_idle)

            # --- Invariant 1: Diagonal Mouse Sweep Cursor Trail Check ---
            sweep_pts = [
                (w // 4, h // 4),
                (w // 2, h // 3),
                (3 * w // 4, h // 2),
                (w // 2, 2 * h // 3),
                (w // 3, h - 22),
                (w // 4, h // 2),
            ]
            # First park cursor at (2, 2) so before/after both have cursor parked in corner
            sess_a.move_mouse(2, 2, w, h)
            time.sleep(0.3)
            _, _, rgb_before_sweep, _ = snap(sess_a, "cursor_before_sweep")
            for sx, sy in sweep_pts:
                sess_a.move_mouse(sx, sy, w, h)
            snap(sess_a, "cursor_mid_sweep")
            sess_a.move_mouse(2, 2, w, h)
            time.sleep(0.3)
            _, _, rgb_after_sweep, _ = snap(sess_a, "cursor_after_sweep")

            inv1 = detect_cursor_trails(
                w, h, rgb_before_sweep, rgb_after_sweep,
                sweep_pts,
                exclude_boxes=[(0, 0, 48, 48), (w - 140, h - 42, w, h)],
            )
            report["invariants"]["inv1_cursor_trails"] = inv1

            # --- Invariant 3: Real Start-Menu Click-Through to PARAGONSET.EXE ---
            log_mark = len(sess_a.full_log())
            sess_a.click_mouse(42, h - 18, w, h)
            time.sleep(1.2)
            _, _, rgb_menu, _ = snap(sess_a, "start_menu_open")
            menu_diff = count_region_diff(w, h, rgb_idle, rgb_menu, 0, max(0, h - 280), min(w, 260), h - 38)
            menu_text = analyze_text_strokes(w, h, rgb_menu, 4, max(0, h - 260), min(w, 240), h - 40)

            # Real mouse click-through: hover 'System Tools' in Start Menu, then click 'Appearance Settings (PARAGONSET)'
            # Exact Win32 GetWindowRect-measured Start Menu rows (27px/row, System Tools submenu wr=121,412,383,550):
            # Row 1: System Tools (h-175), 5th item Appearance Settings (PARAGONSET) center at y=h-65 (y=535)
            sess_a.move_mouse(62, h - 175, w, h)
            time.sleep(0.7)
            sess_a.move_mouse(210, h - 175, w, h)
            time.sleep(0.3)
            sess_a.click_mouse(210, h - 65, w, h)
            time.sleep(0.6)

            # Wait for PARAGONSET launch and full Qt5 DLL load/render under software TCG
            launched = sess_a.wait_for("[PARAGONSHELL] LAUNCH_OK=", timeout=15.0, start_offset=log_mark)
            pset_ready = sess_a.wait_for("[PARAGONSET] READY", timeout=65.0, start_offset=log_mark)
            time.sleep(1.5)
            _, _, rgb_pset, _ = snap(sess_a, "paragonset_open")
            pset_chk = detect_legacy_apex_or_cutout(w, h, rgb_pset)
            pset_diff = count_region_diff(w, h, rgb_idle, rgb_pset, 80, 60, w - 80, h - 60)
            pset_text = analyze_text_strokes(w, h, rgb_pset, 80, 60, w - 80, h - 60, min_row_transitions=8)

            # Close PARAGONSET via Alt+F4 and verify clean desktop + taskbar repaint
            sess_a.send_chord(["alt", "f4"])
            sess_a.wait_for("[PARAGONSET] CLEAN_EXIT=0", timeout=15.0, start_offset=log_mark)
            time.sleep(2.0)
            sess_a.move_mouse(2, 2, w, h)
            time.sleep(0.3)
            _, _, rgb_post_close, _ = snap(sess_a, "post_paragonset_close")
            post_close_chk = detect_legacy_apex_or_cutout(w, h, rgb_post_close)
            # Tightened post-close check: compare desktop, Start-menu/PARAGONSET zone, and taskbar
            # against the clean idle desktop (rgb_after_sweep, cursor parked at 2,2) to catch any
            # stale white/gray PARAGONSET footer, Start menu, or taskbar ghosting.
            post_close_desktop_diff = count_region_diff(w, h, rgb_after_sweep, rgb_post_close, 0, 0, w, h - 42, thresh=36)
            post_close_startmenu_diff = count_region_diff(w, h, rgb_after_sweep, rgb_post_close, 0, max(0, h - 280), min(w, 420), h - 42, thresh=36)
            post_close_taskbar_diff = count_region_diff(w, h, rgb_after_sweep, rgb_post_close, 0, h - 38, max(1, w - 140), h, thresh=36)
            shell_crashed_3 = "[PARAGONSHELL] CLEAN_EXIT" in sess_a.full_log()[log_mark:]

            inv3_pass = (
                menu_diff >= 300
                and menu_text["text_rows"] >= 6
                and launched
                and pset_ready
                and pset_diff >= 1000
                and pset_text["text_rows"] >= 15
                and not pset_chk["legacy_apex_detected"]
                and not post_close_chk["legacy_apex_detected"]
                and not post_close_chk["cutout_detected"]
                and post_close_desktop_diff <= 200
                and post_close_startmenu_diff <= 100
                and post_close_taskbar_diff <= 150
                and not shell_crashed_3
            )
            report["invariants"]["inv3_start_menu_paragonset"] = {
                "pass": inv3_pass,
                "menu_diff": menu_diff,
                "menu_text": menu_text,
                "launched": launched,
                "pset_ready": pset_ready,
                "pset_diff": pset_diff,
                "pset_text": pset_text,
                "pset_legacy_or_cutout": pset_chk,
                "post_close_legacy_or_cutout": post_close_chk,
                "post_close_desktop_diff": post_close_desktop_diff,
                "post_close_startmenu_diff": post_close_startmenu_diff,
                "post_close_taskbar_diff": post_close_taskbar_diff,
                "shell_exited": shell_crashed_3,
            }

            # --- Invariant 4: Live Panel Layout Switching ---
            log_mark4 = len(sess_a.full_log())
            sess_a.click_mouse(42, h - 18, w, h)
            time.sleep(1.0)
            # Real mouse click-through: hover 'Panel Layout' (h-112, y=488), then click 'Top Bar + Floating Dock' (2nd item, h-81, y=519)
            sess_a.move_mouse(62, h - 112, w, h)
            time.sleep(0.7)
            sess_a.move_mouse(210, h - 112, w, h)
            time.sleep(0.3)
            sess_a.click_mouse(210, h - 81, w, h)
            time.sleep(0.6)
            switched_top = sess_a.wait_for("[PARAGONSHELL] PRESET=top-bar-dock", timeout=30.0, start_offset=log_mark4)
            time.sleep(2.0)
            _, _, rgb_top_dock, _ = snap(sess_a, "layout_top_bar_dock")
            top_dock_chk = detect_legacy_apex_or_cutout(w, h, rgb_top_dock)
            top_bar_diff = count_region_diff(w, h, rgb_idle, rgb_top_dock, 0, 0, w, 36)

            # Switch back to Windows Traditional via top-left Paragon button
            log_mark4b = len(sess_a.full_log())
            sess_a.click_mouse(42, 16, w, h)
            time.sleep(1.0)
            # Top-bar Start Menu drops down from y=28 (27px/row): Panel Layout is at y=135, Windows Traditional is 1st item (y=139)
            sess_a.move_mouse(62, 135, w, h)
            time.sleep(0.7)
            sess_a.move_mouse(210, 135, w, h)
            time.sleep(0.3)
            sess_a.click_mouse(210, 139, w, h)
            time.sleep(0.6)
            switched_back = sess_a.wait_for("[PARAGONSHELL] PRESET=windows-traditional", timeout=30.0, start_offset=log_mark4b)
            time.sleep(1.5)
            _, _, rgb_win_trad, _ = snap(sess_a, "layout_windows_traditional")
            win_trad_chk = detect_legacy_apex_or_cutout(w, h, rgb_win_trad)
            shell_crashed_4 = (
                "[PARAGONSHELL] CLEAN_EXIT" in sess_a.full_log()[log_mark4:]
                or "[WINLOGON] SHELL_RESPAWN" in sess_a.full_log()[log_mark4:]
            )

            inv4_pass = (
                switched_top
                and switched_back
                and top_bar_diff >= 400
                and not top_dock_chk["legacy_apex_detected"]
                and not top_dock_chk["cutout_detected"]
                and not win_trad_chk["legacy_apex_detected"]
                and not win_trad_chk["cutout_detected"]
                and not shell_crashed_4
            )
            report["invariants"]["inv4_live_panel_layout_switch"] = {
                "pass": inv4_pass,
                "switched_top_bar_dock": switched_top,
                "switched_back_win_trad": switched_back,
                "top_bar_diff": top_bar_diff,
                "top_dock_chk": top_dock_chk,
                "win_trad_chk": win_trad_chk,
                "shell_crashed_or_respawned": shell_crashed_4,
            }

            # --- Finalize Invariant 2 (Zero Legacy APEX Leak across entire Boot A) ---
            inv2_pass = (
                len(legacy_boot_leaks) == 0
                and not idle_chk["legacy_apex_detected"]
                and not idle_chk["cutout_detected"]
                and not post_close_chk["legacy_apex_detected"]
                and not post_close_chk["cutout_detected"]
                and not top_dock_chk["legacy_apex_detected"]
                and not top_dock_chk["cutout_detected"]
            )
            report["invariants"]["inv2_zero_legacy_apex_leak"] = {
                "pass": inv2_pass,
                "boot_leaks_count": len(legacy_boot_leaks),
                "boot_leaks_sample": legacy_boot_leaks[:3],
                "idle_chk": idle_chk,
                "post_close_chk": post_close_chk,
            }
    finally:
        sess_a.close()

    # -----------------------------------------------------------------------
    # BOOT B: GRUB Verbose Boot / SOS -> Clean Desktop (Invariant 5i)
    # -----------------------------------------------------------------------
    sos_disk = out_dir / f"sos_{profile}.img"
    shutil.copy2(disk_template, sos_disk)
    sess_b = GuiE2ESession(qemu_bin, profile, iso_path, sos_disk, out_dir / f"boot_b_sos_{profile}.log", f"{profile}_sos", boot_order="d")
    sos_ok = False
    sos_logs_seen = False
    try:
        sess_b.start()
        # Tap GRUB hotkey 's' during the 5s GRUB menu window
        for _ in range(12):
            sess_b.tap_key("s", delay=0.05)
            time.sleep(0.35)
            if "[KLOG]" in sess_b.full_log() or "apex_verbose=1" in sess_b.full_log() or "[BOOT64]" in sess_b.full_log():
                break
        time.sleep(3.0)
        snap(sess_b, "grub_sos_scrolling")
        sos_ok = sess_b.wait_for("[PARAGONSHELL] READY ", timeout=90.0)
        log_b = sess_b.full_log()
        sos_logs_seen = ("apex_verbose=1" in log_b or "/SOS" in log_b or "[KLOG64]" in log_b or "[BOOT64]" in log_b)
        snap(sess_b, "grub_sos_desktop")
    finally:
        sess_b.close()

    # -----------------------------------------------------------------------
    # BOOT C: Graphical Installer Step 3 Boot-Mode UI + Dual Reboot (Invariant 5ii)
    # -----------------------------------------------------------------------
    blank_disk = out_dir / f"install_{profile}.img"
    with open(blank_disk, "wb") as bf:
        bf.truncate(512 * 1024 * 1024)

    sess_c = GuiE2ESession(qemu_bin, profile, iso_path, blank_disk, out_dir / f"boot_c_inst_{profile}.log", f"{profile}_inst", boot_order="d")
    step3_toggle_ok = False
    install_complete = False
    try:
        sess_c.start()
        for _ in range(14):
            sess_c.tap_key("i", delay=0.05)
            time.sleep(0.35)
            if "[M68_GUI_INST]" in sess_c.full_log() or "[M68_1_INSTALL_MEDIA]" in sess_c.full_log():
                break
        if sess_c.wait_for("[M68_GUI_INST] PAGE=1_WELCOME", timeout=60.0):
            time.sleep(1.0)
            snap(sess_c, "installer_step1")
            # Step 1 (Welcome) -> Step 2 (Disk Select)
            sess_c.tap_key("ret")
            sess_c.wait_for("[M68_GUI_INST] PAGE=2_DISK_SELECT", timeout=15.0)
            time.sleep(0.8)
            # Step 2 (Disk Select) -> Step 3 (Partition & Boot Mode)
            sess_c.tap_key("ret")
            sess_c.wait_for("[M68_GUI_INST] PAGE=3_PARTITION", timeout=15.0)
            time.sleep(1.0)
            snap(sess_c, "installer_step3_bootmode")
            # Toggle boot mode twice ('b' -> switch, 'b' -> back to detected firmware)
            sess_c.tap_key("b")
            time.sleep(0.6)
            snap(sess_c, "installer_step3_toggled")
            sess_c.tap_key("b")
            time.sleep(0.6)
            log_c = sess_c.full_log()
            step3_toggle_ok = (
                "[INSTALL_UI] STEP3_BOOT_MODE_TOGGLE" in log_c
                or "[INSTALL_UI] BOOT_MODE_CHOICE" in log_c
            )
            # Step 3 -> Step 4 (Confirm)
            sess_c.tap_key("ret")
            sess_c.wait_for("[M68_GUI_INST] PAGE=4_CONFIRM", timeout=15.0)
            time.sleep(0.8)
            # Step 4: first Enter checks the erase confirmation box, second Enter starts Erase & Install
            sess_c.tap_key("ret")
            time.sleep(0.6)
            sess_c.tap_key("ret")
            install_complete = sess_c.wait_for("[M68_GUI_INST] INSTALL_COMPLETE outcome=SUCCESS", timeout=180.0)
            time.sleep(1.0)
            snap(sess_c, "installer_complete")
    finally:
        sess_c.close()

    # Boot C2: Reboot with ISO STILL ATTACHED -> must NOT hang on pitch-black screen
    reboot_iso_attached_ok = False
    if install_complete:
        sess_c2 = GuiE2ESession(qemu_bin, profile, iso_path, blank_disk, out_dir / f"boot_c2_iso_attached_{profile}.log", f"{profile}_c2", boot_order="d")
        try:
            sess_c2.start()
            # Let default GRUB entry auto-boot (5s timeout) with ISO still attached
            reboot_iso_attached_ok = (
                sess_c2.wait_for("[M68_OOBE]", timeout=90.0)
                or sess_c2.wait_for("[PARAGONSHELL] READY ", timeout=20.0)
            )
            w2, h2, rgb2, _ = snap(sess_c2, "post_install_iso_attached")
            if is_pitch_black(w2, h2, rgb2):
                reboot_iso_attached_ok = False
        finally:
            sess_c2.close()

    # Boot C3: Reboot with ISO DETACHED -> clean OOBE / Installed Desktop
    reboot_iso_detached_ok = False
    if install_complete:
        sess_c3 = GuiE2ESession(qemu_bin, profile, None, blank_disk, out_dir / f"boot_c3_iso_detached_{profile}.log", f"{profile}_c3", boot_order="c")
        try:
            sess_c3.start()
            reboot_iso_detached_ok = (
                sess_c3.wait_for("[M68_OOBE]", timeout=90.0)
                or sess_c3.wait_for("[PARAGONSHELL] READY ", timeout=20.0)
            )
            w3, h3, rgb3, _ = snap(sess_c3, "post_install_iso_detached")
            if is_pitch_black(w3, h3, rgb3):
                reboot_iso_detached_ok = False
        finally:
            sess_c3.close()

    inv5_pass = sos_ok and sos_logs_seen and step3_toggle_ok and install_complete and reboot_iso_attached_ok and reboot_iso_detached_ok
    report["invariants"]["inv5_grub_sos_and_installer"] = {
        "pass": inv5_pass,
        "sos_desktop_ready": sos_ok,
        "sos_logs_seen": sos_logs_seen,
        "step3_boot_mode_interactive": step3_toggle_ok,
        "install_complete": install_complete,
        "reboot_iso_attached_ok": reboot_iso_attached_ok,
        "reboot_iso_detached_ok": reboot_iso_detached_ok,
    }

    # Layer 3: Always generate MP4 + Contact Sheet Proof Bundle
    report["proof_bundle"] = build_proof_bundle(frames, out_dir, profile)
    report["overall_pass"] = all(v.get("pass", False) for v in report["invariants"].values())
    (out_dir / f"gui_e2e_report_{profile}.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


# ---------------------------------------------------------------------------
# Self-Test Mode (runs in pr-fast.yml without QEMU)
# ---------------------------------------------------------------------------

def run_self_test() -> int:
    w, h = 800, 600
    # Clean blue desktop buffer
    clean = bytearray([60, 130, 195] * (w * h))
    # 1. Clean cursor sweep -> PASS
    r_ok = detect_cursor_trails(w, h, bytes(clean), bytes(clean), [(100, 100), (400, 300)], [(0, 0, 48, 48)])
    assert r_ok["pass"], f"Expected clean sweep pass, got {r_ok}"
    # 2. Stamped 10x12 black cursor squares along sweep -> FAIL
    trailed = bytearray(clean)
    for y in range(200, 212):
        for x in range(250, 260):
            o = (y * w + x) * 3
            trailed[o:o + 3] = b"\x00\x00\x00"
    r_bad = detect_cursor_trails(w, h, bytes(clean), bytes(trailed), [(100, 100), (400, 300)], [(0, 0, 48, 48)])
    assert not r_bad["pass"], f"Expected cursor trail failure, got {r_bad}"
    # 3. Clean desktop has zero legacy APEX / cutout -> PASS
    c_ok = detect_legacy_apex_or_cutout(w, h, bytes(clean))
    assert not c_ok["legacy_apex_detected"] and not c_ok["cutout_detected"], c_ok
    # 4. Dark-navy #0F172A cutout block -> detected
    cut = bytearray(clean)
    for y in range(100, 260):
        for x in range(100, 260):
            o = (y * w + x) * 3
            cut[o:o + 3] = bytes([0x0F, 0x17, 0x2A])
    c_cut = detect_legacy_apex_or_cutout(w, h, bytes(cut))
    assert c_cut["cutout_detected"], c_cut
    print("[CI_V2_SELF_TEST] PASS (cursor-trail, legacy-APEX, dark-cutout detectors verified)")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Paragon CI v2 Real-GUI Interactive E2E Gate (WO-M74.5)")
    ap.add_argument("--self-test", action="store_true", help="Run pixel-detector unit tests without QEMU")
    ap.add_argument("--profile", choices=["limbo-512m-std", "uefi-1024m-virtio"], default="limbo-512m-std")
    ap.add_argument("--iso", type=Path, help="Path to exact unmodified shipping ISO")
    ap.add_argument("--disk-template", type=Path, help="Path to exact unmodified 512 MiB disk template")
    ap.add_argument("--out-dir", type=Path, default=Path("build/ci_v2_gui_e2e"))
    ap.add_argument("--timeout", type=int, default=120)
    args = ap.parse_args()

    if args.self_test:
        return run_self_test()

    if not args.iso or not args.disk_template:
        ap.error("--iso and --disk-template are required unless --self-test is set")

    qemu_bin = shutil.which("qemu-system-x86_64") or "qemu-system-x86_64"
    report = run_profile(args.profile, args.iso, args.disk_template, args.out_dir, qemu_bin, args.timeout)
    print(json.dumps(report, indent=2), flush=True)
    return 0 if report["overall_pass"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
