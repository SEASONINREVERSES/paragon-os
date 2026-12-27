#!/usr/bin/env python3
"""
Paragon OS Milestone 69 (v0.5.4) Dual-Backend QEMU + QMP Qualification Harness.

Boots Paragon OS in diag mode on both:
  - -machine pc  (BGA linear framebuffer)
  - -machine q35 (virtio-gpu 2D / UEFI OVMF GOP)

Runs:
  1. m69-selftest (verifies paragon-deco presets, Xcursor binary parser,
     32-bpp ARGB HCURSOR, Shell_NotifyIcon push + owner-crash cleanup,
     and 0 leaked bytes across 'Pd69', 'Cr69', 'Tr69')
  2. m69-preset-light, m69-preset-dark, m69-preset-classic with QMP
     screendump captures and non-blank / distinct-preset pixel verification.
"""

import argparse
import hashlib
import json
import os
import select
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def find_ovmf():
    candidates = [
        ("/usr/share/OVMF/OVMF_CODE_4M.fd", "/usr/share/OVMF/OVMF_VARS_4M.fd"),
        ("/usr/share/OVMF/OVMF_CODE.fd", "/usr/share/OVMF/OVMF_VARS.fd"),
        ("/usr/share/edk2/ovmf/OVMF_CODE.fd", "/usr/share/edk2/ovmf/OVMF_VARS.fd"),
    ]
    for code, v in candidates:
        if os.path.exists(code) and os.path.exists(v):
            return ("pflash", code, v)
    for single in ("/usr/share/ovmf/OVMF.fd", "/usr/share/OVMF/OVMF.fd"):
        if os.path.exists(single):
            return ("bios", single, None)
    return None


def ppm_stats(ppm_path: Path):
    raw = ppm_path.read_bytes()
    # Parse P6 header
    idx = 0
    tokens = []
    while len(tokens) < 4 and idx < len(raw):
        while idx < len(raw) and raw[idx] in b" \t\r\n":
            idx += 1
        if idx < len(raw) and raw[idx:idx+1] == b"#":
            while idx < len(raw) and raw[idx:idx+1] != b"\n":
                idx += 1
            continue
        start = idx
        while idx < len(raw) and raw[idx] not in b" \t\r\n":
            idx += 1
        tokens.append(raw[start:idx].decode("ascii"))
    if len(tokens) < 4 or tokens[0] != "P6":
        raise ValueError(f"Not a P6 PPM file: {ppm_path}")
    w, h = int(tokens[1]), int(tokens[2])
    payload = raw[idx + 1:]
    # Sample unique colors and sha256
    digest = hashlib.sha256(payload).hexdigest()
    step = max(3, (len(payload) // 3 // 4000) * 3)
    colors = set()
    non_black = 0
    for off in range(0, len(payload) - 2, step):
        rgb = (payload[off], payload[off + 1], payload[off + 2])
        colors.add(rgb)
        if rgb != (0, 0, 0):
            non_black += 1
    return {
        "width": w,
        "height": h,
        "sha256": digest,
        "sampled_colors": len(colors),
        "non_black_samples": non_black,
    }


def convert_ppm_to_png(ppm_path: Path, png_path: Path):
    try:
        from PIL import Image
        with Image.open(ppm_path) as im:
            im.save(png_path, format="PNG")
        return True
    except Exception:
        shutil.copy2(ppm_path, png_path.with_suffix(".ppm"))
        return False


class QmpClient:
    def __init__(self, sock_path: Path, timeout_s: float = 15.0):
        deadline = time.monotonic() + timeout_s
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(5.0)
        while True:
            try:
                self.sock.connect(str(sock_path))
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise TimeoutError(f"QMP socket not ready: {sock_path}")
                time.sleep(0.1)
        self._buf = b""
        self._recv_json()  # QMP greeting
        self.cmd("qmp_capabilities")

    def _recv_json(self):
        while b"\n" not in self._buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise EOFError("QMP closed")
            self._buf += chunk
        line, self._buf = self._buf.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def cmd(self, execute: str, arguments=None):
        req = {"execute": execute}
        if arguments is not None:
            req["arguments"] = arguments
        self.sock.sendall((json.dumps(req) + "\n").encode("utf-8"))
        while True:
            msg = self._recv_json()
            if "return" in msg or "error" in msg:
                return msg

    def screendump(self, out_ppm: Path):
        res = self.cmd("screendump", {"filename": str(out_ppm)})
        if "error" in res:
            raise RuntimeError(f"QMP screendump failed: {res}")

    def close(self):
        try:
            self.sock.close()
        except Exception:
            pass


def read_until(proc, marker: str, buf: bytearray, timeout_s: float) -> bool:
    deadline = time.monotonic() + timeout_s
    fd = proc.stdout.fileno()
    while time.monotonic() < deadline:
        r, _, _ = select.select([fd], [], [], 0.25)
        if r:
            chunk = os.read(fd, 4096)
            if not chunk:
                break
            buf.extend(chunk)
            if marker.encode("utf-8") in buf:
                return True
        if proc.poll() is not None:
            break
    return marker.encode("utf-8") in buf


def run_machine(machine: str, iso_path: Path, disk_path: Path, out_dir: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=f"m69_{machine}_") as td:
        qmp_sock = Path(td) / "qmp.sock"
        cmd = [
            "qemu-system-x86_64",
            "-machine", machine,
            "-cpu", "qemu64",
            "-m", "256M",
            "-display", "none",
            "-serial", "stdio",
            "-qmp", f"unix:{qmp_sock},server=on,wait=off",
            "-no-reboot",
        ]
        if machine == "q35":
            cmd += [
                "-vga", "none",
                "-device", "virtio-gpu-pci",
                "-drive", f"id=cd0,file={iso_path},format=raw,if=none,readonly=on",
                "-device", "ide-cd,drive=cd0,bus=ide.0,bootindex=1",
                "-drive", f"id=hd0,file={disk_path},format=raw,if=none",
                "-device", "ide-hd,drive=hd0,bus=ide.1,bootindex=2",
            ]
        else:
            cmd += [
                "-vga", "std",
                "-cdrom", str(iso_path),
                "-drive", f"file={disk_path},format=raw,if=ide,index=0,media=disk",
                "-boot", "d",
            ]

        print(f"[M69_QUAL] Booting machine={machine}...", flush=True)
        proc = subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
        )
        log_buf = bytearray()
        qmp = None
        try:
            qmp = QmpClient(qmp_sock, timeout_s=20.0)
            if not read_until(proc, "apex64-krnl>", log_buf, timeout_s=45.0):
                raise RuntimeError(f"Timeout waiting for apex64-krnl> prompt on {machine}")

            # 1. Run m69-selftest
            proc.stdin.write(b"m69-selftest\n")
            proc.stdin.flush()
            if not read_until(proc, "[M69_KERNEL_SELFTEST] PASS pd69=0 cr69=0 tr69=0", log_buf, timeout_s=20.0):
                raise RuntimeError(f"m69-selftest failed or leaked pool bytes on {machine}")
            print(f"[M69_QUAL] {machine}: m69-selftest PASS (pd69=0 cr69=0 tr69=0)", flush=True)

            # 2. Apply all 3 presets & capture QMP screendumps
            presets = [
                ("breeze_light", "m69-preset-light", "Paragon Breeze Light"),
                ("breeze_dark", "m69-preset-dark", "Paragon Breeze Dark"),
                ("classic_nt", "m69-preset-classic", "Classic NT"),
            ]
            shots = {}
            for key, shell_cmd, expected_name in presets:
                proc.stdin.write((shell_cmd + "\n").encode("ascii"))
                proc.stdin.flush()
                marker = f"[M69_PRESET] APPLIED name={expected_name}"
                if not read_until(proc, marker, log_buf, timeout_s=15.0):
                    raise RuntimeError(f"Failed applying preset {expected_name} on {machine}")
                time.sleep(0.3)
                ppm_path = Path(td) / f"m69_{machine}_{key}.ppm"
                qmp.screendump(ppm_path)
                st = ppm_stats(ppm_path)
                png_path = out_dir / f"m69_{machine}_{key}.png"
                convert_ppm_to_png(ppm_path, png_path)
                if st["non_black_samples"] < 50 or st["sampled_colors"] < 3:
                    raise RuntimeError(f"Blank/flat screenshot for {machine}/{key}: {st}")
                shots[key] = st
                print(
                    f"[M69_QUAL] {machine}/{key}: {st['width']}x{st['height']} "
                    f"colors={st['sampled_colors']} sha256={st['sha256'][:12]}",
                    flush=True,
                )

            if shots["breeze_light"]["sha256"] == shots["breeze_dark"]["sha256"]:
                raise RuntimeError(f"{machine}: Breeze Light and Breeze Dark screendumps are identical!")
            if shots["breeze_dark"]["sha256"] == shots["classic_nt"]["sha256"]:
                raise RuntimeError(f"{machine}: Breeze Dark and Classic NT screendumps are identical!")

            return {
                "machine": machine,
                "selftest": "PASS",
                "leaks": {"pd69": 0, "cr69": 0, "tr69": 0},
                "screenshots": shots,
            }
        except Exception:
            print(f"=== SERIAL LOG ({machine}) ===\n" + log_buf.decode("utf-8", errors="replace"))
            raise
        finally:
            if qmp:
                try:
                    qmp.cmd("quit")
                except Exception:
                    pass
                qmp.close()
            try:
                proc.terminate()
                proc.wait(timeout=5)
            except Exception:
                proc.kill()


def self_test():
    with tempfile.TemporaryDirectory(prefix="m69_selftest_") as td:
        p1 = Path(td) / "a.ppm"
        p2 = Path(td) / "b.ppm"
        # Minimal 4x4 P6 PPMs with distinct colors
        pix1 = bytes([240, 240, 240, 61, 174, 233, 35, 38, 41, 10, 20, 30] * 4)
        pix2 = bytes([35, 38, 41, 49, 54, 59, 252, 252, 252, 218, 68, 83] * 4)
        p1.write_bytes(b"P6\n4 4\n255\n" + pix1)
        p2.write_bytes(b"P6\n4 4\n255\n" + pix2)
        s1 = ppm_stats(p1)
        s2 = ppm_stats(p2)
        assert s1["width"] == 4 and s1["height"] == 4
        assert s1["sampled_colors"] >= 3 and s1["non_black_samples"] >= 4
        assert s1["sha256"] != s2["sha256"]
    print("[M69_QUAL_SELF_TEST] PASS (PPM parser + color/hash delta verified)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--machines", default="pc,q35")
    ap.add_argument("--iso", default="build/amd64/apex_os_amd64.iso")
    ap.add_argument("--disk", default="build/amd64/apex_disk64.img")
    ap.add_argument("--out-dir", default="build/m69_qual_artifacts")
    args = ap.parse_args()

    if args.self_test:
        self_test()
        return 0

    iso_path = Path(args.iso)
    disk_path = Path(args.disk)
    out_dir = Path(args.out_dir)
    if not iso_path.exists():
        print(f"ERROR: ISO not found: {iso_path}", file=sys.stderr)
        return 1
    if not disk_path.exists():
        print(f"ERROR: Disk image not found: {disk_path}", file=sys.stderr)
        return 1

    report = {"milestone": "M69", "results": []}
    for m in [x.strip() for x in args.machines.split(",") if x.strip()]:
        res = run_machine(m, iso_path, disk_path, out_dir)
        report["results"].append(res)

    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "m69_qual_report.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"[M69_QUAL] ALL MACHINES PASS ({args.machines}) -> {out_dir / 'm69_qual_report.json'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
