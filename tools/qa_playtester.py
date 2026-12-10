#!/usr/bin/env python3
"""
Spyro 3 PS1 Static Recomp — Automated Playtest & Bug-Logging Harness.

Features:
  - Runs spyro3_game.exe headlessly across all 37 Spyro 3 levels (or presets/subsets)
  - Crash-resilient execution: if one level crashes or hangs, logs the crash and automatically
    resumes testing the remaining levels in a fresh subprocess
  - Pure-Python + NumPy visual analysis (black screen, solid color, frozen frame, SSIM/PSNR diff)
  - Optional golden baseline save (--save-baseline) & reference/DuckStation diff (--ref-dir)
  - Optional Gemini Vision triage (--ai-triage, requires GEMINI_API_KEY)
  - Outputs interactive report.html, bugs.md (ready for an AI coding agent), and results.json
"""

from __future__ import annotations

import argparse
import base64
import datetime as dt
import html
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import time
import urllib.request
import zlib
from pathlib import Path
from typing import Any

import numpy as np


ALL_LEVELS: list[tuple[int, str, str]] = [
    # Sunrise Spring
    (10, "Sunrise Spring Home", "homeworld"),
    (11, "Sunny Villa", "level"),
    (12, "Cloud Spires", "level"),
    (13, "Molten Crater", "level"),
    (14, "Seashell Shore", "level"),
    (15, "Mushroom Speedway", "speedway"),
    (16, "Sheila's Alp", "companion"),
    (17, "Buzz's Dungeon", "boss"),
    (18, "Crawdad Farm", "sparx"),
    # Midday Garden
    (20, "Midday Garden Home", "homeworld"),
    (21, "Icy Peak", "level"),
    (22, "Enchanted Towers", "level"),
    (23, "Spooky Swamp", "level"),
    (24, "Bamboo Terrace", "level"),
    (25, "Country Speedway", "speedway"),
    (26, "Sgt. Byrd's Base", "companion"),
    (27, "Spike's Arena", "boss"),
    (28, "Spider Town", "sparx"),
    # Evening Lake
    (30, "Evening Lake Home", "homeworld"),
    (31, "Frozen Altars", "level"),
    (32, "Lost Fleet", "level"),
    (33, "Fireworks Factory", "level"),
    (34, "Charmed Ridge", "level"),
    (35, "Honey Speedway", "speedway"),
    (36, "Bentley's Outpost", "companion"),
    (37, "Scorch's Pit", "boss"),
    (38, "Starfish Reef", "sparx"),
    # Midnight Mountain
    (40, "Midnight Mountain Home", "homeworld"),
    (41, "Crystal Islands", "level"),
    (42, "Desert Ruins", "level"),
    (43, "Haunted Tomb", "level"),
    (44, "Dino Mines", "level"),
    (45, "Harbor Speedway", "speedway"),
    (46, "Agent 9's Lab", "companion"),
    (47, "Sorceress's Lair", "boss"),
    (48, "Bugbot Factory", "sparx"),
    # Bonus
    (50, "Super Bonus Round", "bonus"),
]

LEVEL_BY_ID = {lid: (name, cat) for lid, name, cat in ALL_LEVELS}

PRESETS: dict[str, list[int]] = {
    "smoke": [10, 11, 20, 30, 40],
    "homeworlds": [10, 20, 30, 40, 50],
    "bosses": [17, 27, 37, 47],
    "companions": [16, 26, 36, 46],
    "sparx": [18, 28, 38, 48],
    "speedways": [15, 25, 35, 45],
    "sunrise": [10, 11, 12, 13, 14, 15, 16, 17, 18],
    "midday": [20, 21, 22, 23, 24, 25, 26, 27, 28],
    "evening": [30, 31, 32, 33, 34, 35, 36, 37, 38],
    "midnight": [40, 41, 42, 43, 44, 45, 46, 47, 48, 50],
    "full": [lid for lid, _, _ in ALL_LEVELS],
    "all": [lid for lid, _, _ in ALL_LEVELS],
}


# ---------------------------------------------------------------------------
# Zero-dependency BMP/PNG I/O + NumPy Visual Metrics (SSIM / PSNR / Diff)
# ---------------------------------------------------------------------------

def read_bmp_rgb(path: Path) -> np.ndarray | None:
    """Reads a 24-bit uncompressed Windows BMP into an (H, W, 3) uint8 RGB array."""
    if not path.is_file():
        return None
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        return None
    pixel_offset = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp != 24 or w <= 0 or h == 0:
        return None
    top_down = h < 0
    h = abs(h)
    row_stride = (w * 3 + 3) & ~3
    need = pixel_offset + row_stride * h
    if len(data) < need:
        return None
    buf = np.frombuffer(data, dtype=np.uint8, offset=pixel_offset, count=row_stride * h)
    rows = buf.reshape((h, row_stride))[:, : w * 3].reshape((h, w, 3))
    if not top_down:
        rows = rows[::-1]
    # BGR -> RGB
    return rows[:, :, ::-1].copy()


def write_png_rgb(rgb: np.ndarray, path: Path) -> None:
    """Writes an (H, W, 3) uint8 RGB NumPy array as a standard PNG file."""
    h, w, c = rgb.shape
    assert c == 3
    raw = bytearray()
    for y in range(h):
        raw.append(0)  # Filter type 0 (None)
        raw.extend(rgb[y].tobytes())
    compressed = zlib.compress(bytes(raw), level=6)

    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = zlib.crc32(tag + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", compressed) + chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)


def read_png_rgb(path: Path) -> np.ndarray | None:
    """Minimal 8-bit RGB/RGBA PNG reader for reference/baseline diffing."""
    if not path.is_file():
        return None
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    pos = 8
    w = h = bit_depth = color_type = 0
    idat = bytearray()
    while pos + 8 <= len(data):
        length, ctype = struct.unpack_from(">I4s", data, pos)
        pos += 8
        payload = data[pos : pos + length]
        pos += length + 4
        if ctype == b"IHDR":
            w, h, bit_depth, color_type = struct.unpack_from(">IIBB", payload, 0)
        elif ctype == b"IDAT":
            idat.extend(payload)
        elif ctype == b"IEND":
            break
    if bit_depth != 8 or color_type not in (2, 6) or w <= 0 or h <= 0:
        return None
    bpp = 3 if color_type == 2 else 4
    stride = w * bpp
    raw = zlib.decompress(bytes(idat))
    out = np.zeros((h, stride), dtype=np.uint8)
    idx = 0
    for y in range(h):
        flt = raw[idx]
        idx += 1
        row = np.frombuffer(raw, dtype=np.uint8, offset=idx, count=stride).astype(np.int32)
        idx += stride
        prev = out[y - 1].astype(np.int32) if y > 0 else np.zeros(stride, dtype=np.int32)
        if flt == 0:
            rec = row
        elif flt == 1:
            rec = row.copy()
            for i in range(bpp, stride):
                rec[i] = (rec[i] + rec[i - bpp]) & 0xFF
        elif flt == 2:
            rec = (row + prev) & 0xFF
        elif flt == 3:
            rec = row.copy()
            for i in range(stride):
                left = rec[i - bpp] if i >= bpp else 0
                rec[i] = (rec[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif flt == 4:
            rec = row.copy()
            for i in range(stride):
                a = rec[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                rec[i] = (rec[i] + pr) & 0xFF
        else:
            return None
        out[y] = rec.astype(np.uint8)
    arr = out.reshape((h, w, bpp))
    return arr[:, :, :3].copy()


def read_image_rgb(path: Path) -> np.ndarray | None:
    ext = path.suffix.lower()
    if ext == ".bmp":
        return read_bmp_rgb(path)
    if ext == ".png":
        return read_png_rgb(path)
    return None


def resize_nearest(img: np.ndarray, target_h: int, target_w: int) -> np.ndarray:
    h, w, _ = img.shape
    if h == target_h and w == target_w:
        return img
    ys = np.linspace(0, h - 1, target_h).astype(np.int32)
    xs = np.linspace(0, w - 1, target_w).astype(np.int32)
    return img[np.ix_(ys, xs)]


def analyze_frame(rgb: np.ndarray) -> dict[str, Any]:
    luma = (0.299 * rgb[:, :, 0] + 0.587 * rgb[:, :, 1] + 0.114 * rgb[:, :, 2]).astype(np.float32)
    h = luma.shape[0]
    # Center crop (exclude top/bottom 15% cutscene letterbox bars) for white/overexposure detection
    center_luma = luma[int(h * 0.15) : int(h * 0.85), :]
    mean_luma = float(np.mean(luma))
    std_luma = float(np.std(luma))
    black_ratio = float(np.mean(luma < 4.0))
    white_ratio = float(np.mean(center_luma > 245.0))
    # Count distinct quantized 4-bit colors to detect flat/solid screens
    q = ((rgb[:, :, 0].astype(np.uint16) >> 4) << 8) | ((rgb[:, :, 1].astype(np.uint16) >> 4) << 4) | (rgb[:, :, 2].astype(np.uint16) >> 4)
    unique_q_colors = int(np.unique(q).size)
    return {
        "width": int(rgb.shape[1]),
        "height": int(rgb.shape[0]),
        "mean_luma": round(mean_luma, 2),
        "std_luma": round(std_luma, 2),
        "black_ratio": round(black_ratio, 4),
        "white_ratio": round(white_ratio, 4),
        "unique_colors_12bit": unique_q_colors,
    }


def compare_frames(a: np.ndarray, b: np.ndarray) -> dict[str, Any]:
    if a.shape != b.shape:
        b = resize_nearest(b, a.shape[0], a.shape[1])
    fa = a.astype(np.float32)
    fb = b.astype(np.float32)
    diff = np.abs(fa - fb)
    mae = float(np.mean(diff))
    mse = float(np.mean((fa - fb) ** 2))
    psnr = 99.9 if mse < 1e-6 else float(10.0 * math.log10((255.0 ** 2) / mse))
    identical_ratio = float(np.mean(np.max(diff, axis=2) <= 2.0))

    # Global + 8x8 block SSIM on luma
    la = 0.299 * fa[:, :, 0] + 0.587 * fa[:, :, 1] + 0.114 * fa[:, :, 2]
    lb = 0.299 * fb[:, :, 0] + 0.587 * fb[:, :, 1] + 0.114 * fb[:, :, 2]
    bh = (la.shape[0] // 8) * 8
    bw = (la.shape[1] // 8) * 8
    la_b = la[:bh, :bw].reshape(bh // 8, 8, bw // 8, 8).transpose(0, 2, 1, 3).reshape(-1, 64)
    lb_b = lb[:bh, :bw].reshape(bh // 8, 8, bw // 8, 8).transpose(0, 2, 1, 3).reshape(-1, 64)
    mu_a = np.mean(la_b, axis=1)
    mu_b = np.mean(lb_b, axis=1)
    var_a = np.var(la_b, axis=1)
    var_b = np.var(lb_b, axis=1)
    cov_ab = np.mean((la_b - mu_a[:, None]) * (lb_b - mu_b[:, None]), axis=1)
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    ssim_blocks = ((2 * mu_a * mu_b + c1) * (2 * cov_ab + c2)) / ((mu_a ** 2 + mu_b ** 2 + c1) * (var_a + var_b + c2))
    ssim = float(np.mean(ssim_blocks))

    return {
        "mae": round(mae, 2),
        "psnr": round(psnr, 2),
        "ssim": round(ssim, 4),
        "identical_ratio": round(identical_ratio, 4),
    }


def make_diff_image(ref_rgb: np.ndarray, got_rgb: np.ndarray) -> np.ndarray:
    if ref_rgb.shape != got_rgb.shape:
        ref_rgb = resize_nearest(ref_rgb, got_rgb.shape[0], got_rgb.shape[1])
    diff_mag = np.max(np.abs(ref_rgb.astype(np.int16) - got_rgb.astype(np.int16)), axis=2).astype(np.float32)
    amp = np.clip(diff_mag * 3.0, 0, 255).astype(np.uint8)
    heat = np.zeros_like(got_rgb)
    heat[:, :, 0] = amp
    heat[:, :, 1] = np.clip(amp // 2, 0, 255).astype(np.uint8)
    heat[:, :, 2] = (255 - amp) // 4
    # Side-by-side: [Reference | Recomp | Amplified Diff]
    return np.concatenate([ref_rgb, got_rgb, heat], axis=1)


# ---------------------------------------------------------------------------
# Optional Gemini Vision Triage (only used when --ai-triage is passed)
# ---------------------------------------------------------------------------

def ai_vision_triage(image_path: Path, level_name: str, issues: list[str]) -> str | None:
    api_key = os.environ.get("GEMINI_API_KEY", "").strip()
    if not api_key or not image_path.is_file():
        return None
    img_b64 = base64.b64encode(image_path.read_bytes()).decode("ascii")
    mime = "image/png" if image_path.suffix.lower() == ".png" else "image/bmp"
    prompt = (
        f"You are QA-reviewing a PlayStation 1 static recompilation screenshot from Spyro 3 ({level_name}). "
        f"Automated checks flagged: {', '.join(issues)}. "
        "In 1-2 concise sentences, describe any visible rendering, geometry, HUD, texture, or black-screen bugs you see (or state if the frame looks visually clean)."
    )
    body = {
        "contents": [
            {
                "parts": [
                    {"text": prompt},
                    {"inline_data": {"mime_type": mime, "data": img_b64}},
                ]
            }
        ]
    }
    url = f"https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent?key={api_key}"
    req = urllib.request.Request(
        url,
        data=json.dumps(body).encode("utf-8"),
        headers={"Content-Type": "application/json"},
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            payload = json.loads(resp.read().decode("utf-8"))
        cands = payload.get("candidates", [])
        if cands:
            parts = cands[0].get("content", {}).get("parts", [])
            return " ".join(p.get("text", "").strip() for p in parts if p.get("text")).strip()
    except Exception as exc:
        return f"(AI triage unavailable: {exc})"
    return None


# ---------------------------------------------------------------------------
# Config & Subprocess Runner
# ---------------------------------------------------------------------------

def read_config_rom_path(root: Path) -> str:
    cfg = root / "config.ini"
    if not cfg.is_file():
        return ""
    for line in cfg.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = line.strip()
        if line.startswith("rom_path="):
            return line.split("=", 1)[1].strip()
    return ""


def parse_events_jsonl(path: Path) -> list[dict[str, Any]]:
    if not path.is_file():
        return []
    out = []
    for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        line = line.strip()
        if not line:
            continue
        try:
            out.append(json.loads(line))
        except json.JSONDecodeError:
            continue
    return out


def run_qa_batch(
    game_exe: Path,
    rom_path: str,
    level_ids: list[int],
    batch_dir: Path,
    play_frames: int,
    load_timeout: int,
    timeout_sec: int,
) -> tuple[int, list[dict[str, Any]], str, str, bool]:
    """Runs spyro3_game.exe for a list of levels and returns (rc, events, stdout, stderr, timed_out)."""
    batch_dir.mkdir(parents=True, exist_ok=True)
    cmd = [
        str(game_exe),
        rom_path,
        "--qa-levels",
        ",".join(str(x) for x in level_ids),
        "--qa-out",
        str(batch_dir),
        "--qa-play-frames",
        str(play_frames),
        "--qa-load-timeout",
        str(load_timeout),
    ]
    timed_out = False
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(game_exe.parent.parent),
            capture_output=True,
            text=True,
            timeout=timeout_sec,
        )
        rc = proc.returncode
        stdout, stderr = proc.stdout, proc.stderr
    except subprocess.TimeoutExpired as exc:
        timed_out = True
        rc = -999
        stdout = (exc.stdout or "") if isinstance(exc.stdout, str) else ""
        stderr = (exc.stderr or "") if isinstance(exc.stderr, str) else ""

    events = parse_events_jsonl(batch_dir / "qa_events.jsonl")
    return rc, events, stdout, stderr, timed_out


def execute_levels_resilient(
    game_exe: Path,
    rom_path: str,
    level_ids: list[int],
    work_dir: Path,
    play_frames: int,
    load_timeout: int,
    per_level_timeout_sec: int,
    isolated: bool,
) -> tuple[list[dict[str, Any]], list[dict[str, Any]]]:
    """
    Runs all requested levels. In batched mode, if a crash or hang occurs mid-batch,
    records the failing level and automatically restarts a fresh subprocess for the remaining levels.
    """
    remaining = list(level_ids)
    completed_results: list[dict[str, Any]] = []
    boot_events: list[dict[str, Any]] = []
    batch_num = 0

    while remaining:
        batch_num += 1
        chunk = [remaining[0]] if isolated else list(remaining)
        batch_dir = work_dir / f"batch_{batch_num:02d}"
        timeout_sec = max(60, 45 + len(chunk) * per_level_timeout_sec)

        print(f"[HARNESS] Batch #{batch_num}: testing {len(chunk)} level(s): {chunk} (timeout={timeout_sec}s)")
        rc, events, stdout, stderr, timed_out = run_qa_batch(
            game_exe, rom_path, chunk, batch_dir, play_frames, load_timeout, timeout_sec
        )
        (batch_dir / "stdout.log").write_text(stdout, encoding="utf-8", errors="ignore")
        (batch_dir / "stderr.log").write_text(stderr, encoding="utf-8", errors="ignore")

        done_in_batch: set[int] = set()
        crash_ev: dict[str, Any] | None = None
        boot_timeout_ev: dict[str, Any] | None = None

        for ev in events:
            et = ev.get("event")
            if et == "boot_ok":
                ev["_batch_dir"] = str(batch_dir)
                boot_events.append(ev)
            elif et == "boot_timeout":
                ev["_batch_dir"] = str(batch_dir)
                boot_timeout_ev = ev
                boot_events.append(ev)
            elif et == "level_result":
                ev["_batch_dir"] = str(batch_dir)
                completed_results.append(ev)
                done_in_batch.add(int(ev["level_id"]))
            elif et == "crash":
                ev["_batch_dir"] = str(batch_dir)
                crash_ev = ev

        if boot_timeout_ev and not done_in_batch:
            print("[HARNESS] Boot timed out before reaching Sunrise Spring; aborting remaining levels.")
            for lid in chunk:
                name, cat = LEVEL_BY_ID.get(lid, (f"Level {lid}", "unknown"))
                completed_results.append({
                    "event": "level_result",
                    "level_id": lid,
                    "level_name": name,
                    "category": cat,
                    "load_ok": False,
                    "status": "boot_timeout",
                    "notes": f"Initial boot timed out (gs={boot_timeout_ev.get('gs')}, lvl_st={boot_timeout_ev.get('lvl_st')})",
                    "error_bmp": boot_timeout_ev.get("bmp", ""),
                    "_batch_dir": str(batch_dir),
                })
            break

        # Advance remaining past all levels that completed cleanly
        remaining = [lid for lid in remaining if lid not in done_in_batch]

        # If process crashed or hung mid-batch, attribute failure to the next unfinished level and resume after it
        if (rc != 0 or timed_out or crash_ev is not None) and remaining:
            failed_lid = int(crash_ev["target_level"]) if (crash_ev and int(crash_ev.get("target_level", -1)) in remaining) else remaining[0]
            name, cat = LEVEL_BY_ID.get(failed_lid, (f"Level {failed_lid}", "unknown"))
            if crash_ev:
                note = (
                    f"Win32 Exception 0x{int(crash_ev.get('exception_code', 0)):08X} at "
                    f"PC=0x{int(crash_ev.get('pc', 0)):08X} last_fn=0x{int(crash_ev.get('last_func', 0)):08X} "
                    f"last_dispatch=0x{int(crash_ev.get('last_dispatch', 0)):08X} (gs={crash_ev.get('gs')})"
                )
                status = "crash"
                err_bmp = crash_ev.get("bmp", "")
            elif timed_out:
                note = f"Subprocess hung and hit wall-clock timeout ({timeout_sec}s)"
                status = "hang_timeout"
                err_bmp = ""
            else:
                note = f"Process exited abnormally with return code {rc}"
                status = "crash"
                err_bmp = ""

            print(f"[HARNESS] Level {failed_lid} ({name}) FAILED ({status}): {note}")
            completed_results.append({
                "event": "level_result",
                "level_id": failed_lid,
                "level_name": name,
                "category": cat,
                "load_ok": False,
                "status": status,
                "notes": note,
                "error_bmp": err_bmp,
                "_batch_dir": str(batch_dir),
            })
            remaining = [lid for lid in remaining if lid != failed_lid]
        elif not done_in_batch and remaining:
            # Process exited 0 without producing results for the next level (unexpected halt)
            failed_lid = remaining.pop(0)
            name, cat = LEVEL_BY_ID.get(failed_lid, (f"Level {failed_lid}", "unknown"))
            completed_results.append({
                "event": "level_result",
                "level_id": failed_lid,
                "level_name": name,
                "category": cat,
                "load_ok": False,
                "status": "early_halt",
                "notes": "Process halted before finishing level test (check stdout.log / stderr.log)",
                "_batch_dir": str(batch_dir),
            })

    return completed_results, boot_events


# ---------------------------------------------------------------------------
# Bug Classification & Visual Analysis
# ---------------------------------------------------------------------------

def evaluate_level(
    res: dict[str, Any],
    img_dir: Path,
    ref_dir: Path | None,
    save_baseline_dir: Path | None,
    ssim_threshold: float,
    ai_triage: bool,
) -> dict[str, Any]:
    lid = int(res["level_id"])
    name = res.get("level_name") or LEVEL_BY_ID.get(lid, (f"Level {lid}", "unknown"))[0]
    cat = res.get("category") or LEVEL_BY_ID.get(lid, (f"Level {lid}", "unknown"))[1]
    batch_dir = Path(res.get("_batch_dir", "."))

    bugs: list[dict[str, str]] = []
    pngs: dict[str, str] = {}
    frame_metrics: dict[str, Any] = {}

    def add_bug(severity: str, code: str, message: str) -> None:
        bugs.append({"severity": severity, "code": code, "message": message})

    # Convert BMPs -> PNGs inside report/images/
    loaded_rgbs: dict[str, np.ndarray] = {}
    for key in ("spawn_bmp", "action_bmp", "pause_bmp", "error_bmp"):
        rel = res.get(key, "")
        if not rel:
            continue
        src = batch_dir / rel
        rgb = read_bmp_rgb(src)
        if rgb is not None:
            tag = key.replace("_bmp", "")
            loaded_rgbs[tag] = rgb
            png_name = f"lvl_{lid:02d}_{tag}.png"
            write_png_rgb(rgb, img_dir / png_name)
            pngs[tag] = f"images/{png_name}"
            frame_metrics[tag] = analyze_frame(rgb)
            if save_baseline_dir is not None and tag in ("spawn", "action"):
                write_png_rgb(rgb, save_baseline_dir / png_name)

    status = res.get("status", "unknown")
    if status in ("crash", "hang_timeout", "boot_timeout", "early_halt"):
        add_bug("CRITICAL", status.upper(), res.get("notes", f"Level failed with {status}"))
    elif status == "load_timeout" or not res.get("load_ok", False):
        add_bug("CRITICAL", "LOAD_TIMEOUT", res.get("notes", "Level did not reach live gameplay within timeout"))
    else:
        # Telemetry checks
        play_vb = max(1, int(res.get("play_vblanks", 1)))
        play_flips = int(res.get("play_flips", 0))
        play_draws = int(res.get("play_draws", 0))
        max_freeze = int(res.get("max_freeze_vblanks", 0))
        spu_nz = int(res.get("play_spu_non_zero", 0))
        spu_under = int(res.get("play_spu_underruns", 0))
        fallbacks = int(res.get("play_fallbacks", 0))
        max_disp = float(res.get("max_displacement", 0.0))

        if play_flips == 0:
            add_bug("CRITICAL", "ZERO_DISPLAY_FLIPS", f"Zero GPU display flips across {play_vb} gameplay VBlanks")
        elif play_flips < play_vb * 0.15:
            add_bug("HIGH", "LOW_FRAMERATE_STALL", f"Only {play_flips} display flips in {play_vb} VBlanks (expected ~{play_vb // 2})")

        if max_freeze >= 30:
            add_bug("HIGH", "DISPLAY_FREEZE", f"Display froze for {max_freeze} consecutive VBlanks during active input")

        if play_draws == 0:
            add_bug("CRITICAL", "ZERO_GPU_DRAWS", "Zero GP0 draw calls recorded during active gameplay")

        # Visual checks on spawn & action frames
        for tag in ("spawn", "action"):
            fm = frame_metrics.get(tag)
            if not fm:
                continue
            if fm["black_ratio"] >= 0.97 or fm["mean_luma"] < 4.0:
                add_bug("CRITICAL", f"BLACK_SCREEN_{tag.upper()}", f"{tag} frame is nearly/completely black (mean_luma={fm['mean_luma']}, black={fm['black_ratio']*100:.1f}%)")
            elif fm.get("white_ratio", 0.0) >= 0.70:
                add_bug("HIGH", f"WHITE_OVEREXPOSED_{tag.upper()}", f"{tag} frame is blown-out white ({fm['white_ratio']*100:.1f}% near-white in active viewport — possible stuck fade/blend bug)")
            elif fm["std_luma"] < 3.0 or fm["unique_colors_12bit"] <= 4:
                add_bug("HIGH", f"SOLID_SCREEN_{tag.upper()}", f"{tag} frame appears flat/solid (std_luma={fm['std_luma']}, unique_colors={fm['unique_colors_12bit']})")

        if "spawn" in loaded_rgbs and "action" in loaded_rgbs:
            motion_cmp = compare_frames(loaded_rgbs["spawn"], loaded_rgbs["action"])
            frame_metrics["spawn_vs_action"] = motion_cmp
            if motion_cmp["identical_ratio"] >= 0.997 and motion_cmp["mae"] < 0.5:
                add_bug("HIGH", "FROZEN_FRAMEBUFFER", f"Spawn and post-input action frames are {motion_cmp['identical_ratio']*100:.2f}% identical despite 4s of movement/camera inputs")

        # Player movement responsiveness check
        if cat in ("homeworld", "level", "companion", "bonus") and max_disp < 5.0:
            add_bug("MEDIUM", "NO_PLAYER_MOVEMENT", f"Spyro coordinates barely changed (max displacement={max_disp:.1f}) during movement inputs")

        # Pause menu responsiveness check
        if res.get("pause_tested", False):
            if not res.get("pause_entered", False):
                sev = "LOW" if cat in ("boss", "sparx", "speedway") else "MEDIUM"
                add_bug(sev, "PAUSE_NOT_ENTERED", "Start button press did not transition game_state to Pause (gs=4)")
            elif not res.get("pause_resumed", False):
                add_bug("HIGH", "PAUSE_STUCK", "Entered Pause menu (gs=4) but failed to resume gameplay (gs=0)")

        # Audio checks
        if spu_nz == 0:
            add_bug("MEDIUM", "AUDIO_SILENT", "SPU produced zero non-zero audio samples during active gameplay")
        if spu_under >= 200:
            add_bug("MEDIUM", "SPU_CD_UNDERRUNS_HIGH", f"{spu_under} SPU CD-XA buffer underruns during {play_vb} gameplay VBlanks")
        elif spu_under > 0:
            add_bug("LOW", "SPU_CD_UNDERRUNS", f"{spu_under} SPU CD-XA buffer underruns during gameplay")

        # Recompiler coverage / interpreter fallback check
        fb_per_vb = fallbacks / play_vb
        if fb_per_vb > 25.0:
            add_bug("LOW", "HEAVY_INTERP_FALLBACKS", f"{fallbacks:,} interpreter fallbacks ({fb_per_vb:.1f}/vb) — hot dynamic overlay code not statically recompiled")

        # Optional reference / DuckStation image comparison
        if ref_dir is not None and "spawn" in loaded_rgbs:
            ref_candidates = [
                ref_dir / f"lvl_{lid:02d}_spawn.png",
                ref_dir / f"lvl_{lid:02d}_spawn.bmp",
                ref_dir / f"lvl_{lid:02d}.png",
                ref_dir / f"lvl_{lid:02d}.bmp",
            ]
            ref_path = next((p for p in ref_candidates if p.is_file()), None)
            if ref_path is not None:
                ref_rgb = read_image_rgb(ref_path)
                if ref_rgb is not None:
                    rcmp = compare_frames(ref_rgb, loaded_rgbs["spawn"])
                    frame_metrics["ref_diff"] = rcmp
                    if rcmp["ssim"] < ssim_threshold:
                        diff_img = make_diff_image(ref_rgb, loaded_rgbs["spawn"])
                        diff_name = f"lvl_{lid:02d}_refdiff.png"
                        write_png_rgb(diff_img, img_dir / diff_name)
                        pngs["refdiff"] = f"images/{diff_name}"
                        sev = "HIGH" if rcmp["ssim"] < (ssim_threshold - 0.15) else "MEDIUM"
                        add_bug(sev, "VISUAL_DIFF_VS_REF", f"Spawn frame SSIM={rcmp['ssim']:.3f} < {ssim_threshold:.2f} vs {ref_path.name} (PSNR={rcmp['psnr']} dB, MAE={rcmp['mae']})")

    # Optional AI Vision Triage on flagged levels
    ai_note = None
    has_high_plus = any(b["severity"] in ("CRITICAL", "HIGH") for b in bugs)
    if ai_triage and has_high_plus:
        pick = pngs.get("refdiff") or pngs.get("error") or pngs.get("action") or pngs.get("spawn")
        if pick:
            ai_note = ai_vision_triage(img_dir.parent / pick, name, [b["code"] for b in bugs])

    # Determine overall verdict
    sevs = {b["severity"] for b in bugs}
    if "CRITICAL" in sevs or "HIGH" in sevs:
        verdict = "FAIL"
    elif "MEDIUM" in sevs or "LOW" in sevs:
        verdict = "WARN"
    else:
        verdict = "PASS"

    return {
        "level_id": lid,
        "level_name": name,
        "category": cat,
        "verdict": verdict,
        "status": status,
        "load_ok": bool(res.get("load_ok", False)),
        "load_vblanks": int(res.get("load_vblanks", 0)),
        "load_wall_ms": round(float(res.get("load_wall_ms", 0.0)), 1),
        "play_vblanks": int(res.get("play_vblanks", 0)),
        "play_wall_ms": round(float(res.get("play_wall_ms", 0.0)), 1),
        "play_draws": int(res.get("play_draws", 0)),
        "play_flips": int(res.get("play_flips", 0)),
        "play_spu_underruns": int(res.get("play_spu_underruns", 0)),
        "play_spu_non_zero": int(res.get("play_spu_non_zero", 0)),
        "play_fallbacks": int(res.get("play_fallbacks", 0)),
        "max_freeze_vblanks": int(res.get("max_freeze_vblanks", 0)),
        "max_displacement": round(float(res.get("max_displacement", 0.0)), 1),
        "pause_entered": bool(res.get("pause_entered", False)),
        "pause_resumed": bool(res.get("pause_resumed", False)),
        "disp": f"{res.get('disp_w', 0)}x{res.get('disp_h', 0)}",
        "pngs": pngs,
        "frame_metrics": frame_metrics,
        "bugs": bugs,
        "ai_triage": ai_note,
        "notes": res.get("notes", ""),
    }


# ---------------------------------------------------------------------------
# Report Generators (Markdown + Interactive HTML + JSON)
# ---------------------------------------------------------------------------

def write_markdown_report(out_path: Path, run_meta: dict[str, Any], evaluated: list[dict[str, Any]]) -> None:
    sev_order = {"CRITICAL": 0, "HIGH": 1, "MEDIUM": 2, "LOW": 3}
    all_bugs: list[tuple[dict[str, Any], dict[str, str]]] = []
    for item in evaluated:
        for b in item["bugs"]:
            all_bugs.append((item, b))
    all_bugs.sort(key=lambda pair: (sev_order.get(pair[1]["severity"], 9), pair[0]["level_id"]))

    n_pass = sum(1 for x in evaluated if x["verdict"] == "PASS")
    n_warn = sum(1 for x in evaluated if x["verdict"] == "WARN")
    n_fail = sum(1 for x in evaluated if x["verdict"] == "FAIL")

    lines = [
        "# Spyro 3 Automated Playtest Bug Report",
        "",
        f"- **Run:** `{run_meta['run_id']}` ({run_meta['timestamp']})",
        f"- **Preset / Levels:** `{run_meta['levels_spec']}` ({len(evaluated)} levels tested)",
        f"- **Summary:** **{n_pass} PASS** | **{n_warn} WARN** | **{n_fail} FAIL** | **{len(all_bugs)} total issues logged**",
        f"- **Total Wall Time:** {run_meta['total_wall_sec']:.1f}s",
        "",
        "## Prioritized Bug List",
        "",
    ]
    if not all_bugs:
        lines.append("No bugs detected across tested levels!")
    else:
        lines.append("| Severity | Level | Bug Code | Details |")
        lines.append("| :--- | :--- | :--- | :--- |")
        for item, b in all_bugs:
            lines.append(
                f"| **{b['severity']}** | `{item['level_id']}` {item['level_name']} | `{b['code']}` | {b['message']} |"
            )

    lines += [
        "",
        "## Per-Level Telemetry",
        "",
        "| ID | Level | Verdict | Load (ms) | Flips | Draws | Move Δ | Pause | Underruns | Fallbacks |",
        "| :--- | :--- | :--- | ---: | ---: | ---: | ---: | :---: | ---: | ---: |",
    ]
    for x in evaluated:
        pause_str = f"{'Y' if x['pause_entered'] else 'N'}/{'Y' if x['pause_resumed'] else 'N'}"
        lines.append(
            f"| {x['level_id']} | {x['level_name']} | **{x['verdict']}** | {x['load_wall_ms']:.0f} | "
            f"{x['play_flips']} | {x['play_draws']:,} | {x['max_displacement']:.0f} | {pause_str} | "
            f"{x['play_spu_underruns']} | {x['play_fallbacks']:,} |"
        )
    lines.append("")
    out_path.write_text("\n".join(lines), encoding="utf-8")


def write_html_report(out_path: Path, run_meta: dict[str, Any], evaluated: list[dict[str, Any]]) -> None:
    n_pass = sum(1 for x in evaluated if x["verdict"] == "PASS")
    n_warn = sum(1 for x in evaluated if x["verdict"] == "WARN")
    n_fail = sum(1 for x in evaluated if x["verdict"] == "FAIL")
    total_bugs = sum(len(x["bugs"]) for x in evaluated)

    cards_html = []
    for x in evaluated:
        v = x["verdict"]
        badge_cls = "pass" if v == "PASS" else ("warn" if v == "WARN" else "fail")
        bugs_html = ""
        if x["bugs"]:
            items = []
            for b in x["bugs"]:
                scls = b["severity"].lower()
                items.append(
                    f"<li><span class='sev sev-{scls}'>{html.escape(b['severity'])}</span> "
                    f"<code>{html.escape(b['code'])}</code> — {html.escape(b['message'])}</li>"
                )
            bugs_html = "<ul class='bug-list'>" + "".join(items) + "</ul>"
        else:
            bugs_html = "<div class='clean'>No anomalies detected.</div>"

        if x.get("ai_triage"):
            bugs_html += f"<div class='ai-box'><strong>AI Vision Triage:</strong> {html.escape(x['ai_triage'])}</div>"

        imgs = []
        for tag, label in (("spawn", "Spawn"), ("action", "After Input"), ("pause", "Pause"), ("error", "Crash/Timeout"), ("refdiff", "Ref Diff")):
            rel = x["pngs"].get(tag)
            if rel:
                imgs.append(
                    f"<figure><a href='{html.escape(rel)}' target='_blank'>"
                    f"<img src='{html.escape(rel)}' loading='lazy' alt='{html.escape(label)}'></a>"
                    f"<figcaption>{html.escape(label)}</figcaption></figure>"
                )
        gallery = "<div class='gallery'>" + "".join(imgs) + "</div>" if imgs else ""

        cards_html.append(f"""
        <section class="card" data-verdict="{v}">
          <div class="card-head">
            <div>
              <span class="lid">#{x['level_id']}</span>
              <strong>{html.escape(x['level_name'])}</strong>
              <span class="cat">{html.escape(x['category'])}</span>
            </div>
            <span class="badge {badge_cls}">{v}</span>
          </div>
          <div class="metrics">
            <span>Load: <b>{x['load_wall_ms']:.0f} ms</b> ({x['load_vblanks']} vb)</span>
            <span>Flips: <b>{x['play_flips']}</b></span>
            <span>Draws: <b>{x['play_draws']:,}</b></span>
            <span>Move Δ: <b>{x['max_displacement']:.0f}</b></span>
            <span>Pause: <b>{'OK' if (x['pause_entered'] and x['pause_resumed']) else 'N/A'}</b></span>
            <span>SPU Underruns: <b>{x['play_spu_underruns']}</b></span>
            <span>Fallbacks: <b>{x['play_fallbacks']:,}</b></span>
          </div>
          {bugs_html}
          {gallery}
        </section>
        """)

    page = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Spyro 3 Automated QA Report — {html.escape(run_meta['run_id'])}</title>
<style>
  :root {{ --bg:#0e1117; --card:#161b22; --border:#30363d; --text:#e6edf3; --muted:#8b949e; }}
  body {{ font-family: system-ui, -apple-system, Segoe UI, sans-serif; background: var(--bg); color: var(--text); margin: 0; padding: 24px; }}
  h1 {{ margin: 0 0 6px 0; font-size: 24px; }}
  .sub {{ color: var(--muted); margin-bottom: 18px; font-size: 14px; }}
  .summary {{ display: flex; gap: 12px; flex-wrap: wrap; margin-bottom: 18px; }}
  .stat {{ background: var(--card); border: 1px solid var(--border); border-radius: 10px; padding: 12px 18px; min-width: 110px; }}
  .stat .num {{ font-size: 24px; font-weight: 700; }}
  .stat .lbl {{ font-size: 12px; color: var(--muted); text-transform: uppercase; }}
  .filters {{ margin-bottom: 18px; display: flex; gap: 8px; }}
  .filters button {{ background: var(--card); color: var(--text); border: 1px solid var(--border); padding: 6px 14px; border-radius: 8px; cursor: pointer; }}
  .filters button.active {{ background: #238636; border-color: #2ea043; }}
  .card {{ background: var(--card); border: 1px solid var(--border); border-radius: 12px; padding: 14px 16px; margin-bottom: 14px; }}
  .card-head {{ display: flex; justify-content: space-between; align-items: center; margin-bottom: 8px; }}
  .lid {{ color: #58a6ff; font-weight: 700; margin-right: 6px; }}
  .cat {{ font-size: 12px; color: var(--muted); background: #21262d; padding: 2px 8px; border-radius: 999px; margin-left: 8px; }}
  .badge {{ font-size: 12px; font-weight: 700; padding: 3px 10px; border-radius: 999px; }}
  .badge.pass {{ background: #1f4d2e; color: #56d364; }}
  .badge.warn {{ background: #4d3800; color: #e3b341; }}
  .badge.fail {{ background: #5a1d1d; color: #ff7b72; }}
  .metrics {{ display: flex; flex-wrap: wrap; gap: 14px; font-size: 13px; color: var(--muted); margin-bottom: 10px; }}
  .metrics b {{ color: var(--text); }}
  .bug-list {{ margin: 6px 0 10px 0; padding-left: 18px; font-size: 13px; }}
  .bug-list li {{ margin-bottom: 4px; }}
  .sev {{ font-size: 11px; font-weight: 700; padding: 1px 6px; border-radius: 4px; margin-right: 4px; }}
  .sev-critical {{ background: #b62324; color: #fff; }}
  .sev-high {{ background: #da3633; color: #fff; }}
  .sev-medium {{ background: #9e6a03; color: #fff; }}
  .sev-low {{ background: #30363d; color: #c9d1d9; }}
  .clean {{ font-size: 13px; color: #56d364; margin-bottom: 8px; }}
  .ai-box {{ background: #1c2128; border-left: 3px solid #a371f7; padding: 8px 12px; margin: 8px 0; font-size: 13px; }}
  .gallery {{ display: flex; gap: 10px; flex-wrap: wrap; margin-top: 8px; }}
  figure {{ margin: 0; background: #0d1117; border: 1px solid var(--border); border-radius: 8px; padding: 6px; }}
  figure img {{ display: block; width: 256px; height: auto; image-rendering: pixelated; border-radius: 4px; }}
  figcaption {{ text-align: center; font-size: 11px; color: var(--muted); margin-top: 4px; }}
</style>
</head>
<body>
  <h1>Spyro 3 Automated Playtest &amp; Bug Report</h1>
  <div class="sub">Run <code>{html.escape(run_meta['run_id'])}</code> &bull; {html.escape(run_meta['timestamp'])} &bull; Spec: <code>{html.escape(run_meta['levels_spec'])}</code> &bull; Wall time: {run_meta['total_wall_sec']:.1f}s</div>
  <div class="summary">
    <div class="stat"><div class="num">{len(evaluated)}</div><div class="lbl">Levels</div></div>
    <div class="stat"><div class="num" style="color:#56d364">{n_pass}</div><div class="lbl">Pass</div></div>
    <div class="stat"><div class="num" style="color:#e3b341">{n_warn}</div><div class="lbl">Warn</div></div>
    <div class="stat"><div class="num" style="color:#ff7b72">{n_fail}</div><div class="lbl">Fail</div></div>
    <div class="stat"><div class="num">{total_bugs}</div><div class="lbl">Logged Issues</div></div>
  </div>
  <div class="filters">
    <button class="active" onclick="filterCards('ALL', this)">All ({len(evaluated)})</button>
    <button onclick="filterCards('FAIL', this)">Fail ({n_fail})</button>
    <button onclick="filterCards('WARN', this)">Warn ({n_warn})</button>
    <button onclick="filterCards('PASS', this)">Pass ({n_pass})</button>
  </div>
  {"".join(cards_html)}
<script>
function filterCards(verdict, btn) {{
  document.querySelectorAll('.filters button').forEach(b => b.classList.remove('active'));
  btn.classList.add('active');
  document.querySelectorAll('.card').forEach(c => {{
    c.style.display = (verdict === 'ALL' || c.dataset.verdict === verdict) ? '' : 'none';
  }});
}}
</script>
</body>
</html>"""
    out_path.write_text(page, encoding="utf-8")


# ---------------------------------------------------------------------------
# Main CLI
# ---------------------------------------------------------------------------

def resolve_levels(spec: str) -> list[int]:
    low = spec.strip().lower()
    if low in PRESETS:
        return list(PRESETS[low])
    out = []
    for tok in spec.replace(",", " ").split():
        tok = tok.strip()
        if tok:
            out.append(int(tok))
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description="Spyro 3 Automated Playtest & Bug-Logging Harness")
    parser.add_argument("--levels", default="smoke", help="Preset (smoke, homeworlds, sunrise, midday, evening, midnight, bosses, full/all) or comma-separated IDs (e.g. 10,11,20)")
    parser.add_argument("--rom", default="", help="Path to Spyro 3 (USA v1.1) .bin/.cue (defaults to config.ini)")
    parser.add_argument("--exe", default="build/spyro3_game.exe", help="Path to spyro3_game.exe")
    parser.add_argument("--out-root", default="qa_reports", help="Root folder for generated QA reports")
    parser.add_argument("--play-frames", type=int, default=240, help="Active gameplay VBlanks per level (default: 240 = 4s)")
    parser.add_argument("--load-timeout", type=int, default=2400, help="Max VBlanks to wait for a level to load (default: 2400)")
    parser.add_argument("--per-level-timeout", type=int, default=90, help="Wall-clock timeout budget per level in seconds (default: 90)")
    parser.add_argument("--isolated", action="store_true", help="Spawn a fresh spyro3_game.exe process per level")
    parser.add_argument("--ref-dir", default="", help="Optional directory of reference/DuckStation/baseline PNG/BMP screenshots for visual diffing")
    parser.add_argument("--save-baseline", default="", help="Optional directory to save captured spawn/action PNGs as a regression baseline")
    parser.add_argument("--ssim-threshold", type=float, default=0.90, help="SSIM threshold for reference image diff warnings (default: 0.90)")
    parser.add_argument("--ai-triage", action="store_true", help="Send flagged screenshots to Gemini Vision for plain-English triage (requires GEMINI_API_KEY)")
    args = parser.parse_args()

    root = Path(__file__).resolve().parent.parent
    game_exe = Path(args.exe)
    if not game_exe.is_absolute():
        game_exe = root / game_exe
    if not game_exe.is_file():
        print(f"[ERROR] Game executable not found: {game_exe}", file=sys.stderr)
        return 1

    rom_path = args.rom.strip() or read_config_rom_path(root)
    if not rom_path or not Path(rom_path).is_file():
        print(f"[ERROR] Spyro 3 ROM not found: {rom_path!r}. Pass --rom <path> or configure config.ini.", file=sys.stderr)
        return 1

    level_ids = resolve_levels(args.levels)
    if not level_ids:
        print("[ERROR] No levels specified.", file=sys.stderr)
        return 1

    run_id = dt.datetime.now().strftime("%Y%m%d_%H%M%S") + "_" + args.levels.replace(",", "_")[:24]
    report_dir = (root / args.out_root / run_id) if not Path(args.out_root).is_absolute() else (Path(args.out_root) / run_id)
    work_dir = report_dir / "raw"
    img_dir = report_dir / "images"
    img_dir.mkdir(parents=True, exist_ok=True)

    ref_dir = Path(args.ref_dir) if args.ref_dir else None
    save_baseline_dir = Path(args.save_baseline) if args.save_baseline else None
    if save_baseline_dir is not None:
        save_baseline_dir.mkdir(parents=True, exist_ok=True)

    t0 = time.perf_counter()
    raw_results, boot_events = execute_levels_resilient(
        game_exe=game_exe,
        rom_path=rom_path,
        level_ids=level_ids,
        work_dir=work_dir,
        play_frames=args.play_frames,
        load_timeout=args.load_timeout,
        per_level_timeout_sec=args.per_level_timeout,
        isolated=args.isolated,
    )
    total_sec = time.perf_counter() - t0

    # Preserve requested level order
    res_by_id = {int(r["level_id"]): r for r in raw_results}
    evaluated = []
    for lid in level_ids:
        if lid in res_by_id:
            evaluated.append(
                evaluate_level(
                    res_by_id[lid],
                    img_dir=img_dir,
                    ref_dir=ref_dir,
                    save_baseline_dir=save_baseline_dir,
                    ssim_threshold=args.ssim_threshold,
                    ai_triage=args.ai_triage,
                )
            )

    run_meta = {
        "run_id": run_id,
        "timestamp": dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
        "levels_spec": args.levels,
        "level_ids": level_ids,
        "rom_path": rom_path,
        "total_wall_sec": round(total_sec, 2),
        "boot_events": boot_events,
    }

    (report_dir / "results.json").write_text(
        json.dumps({"meta": run_meta, "levels": evaluated}, indent=2),
        encoding="utf-8",
    )
    write_markdown_report(report_dir / "bugs.md", run_meta, evaluated)
    write_html_report(report_dir / "report.html", run_meta, evaluated)

    n_pass = sum(1 for x in evaluated if x["verdict"] == "PASS")
    n_warn = sum(1 for x in evaluated if x["verdict"] == "WARN")
    n_fail = sum(1 for x in evaluated if x["verdict"] == "FAIL")
    total_bugs = sum(len(x["bugs"]) for x in evaluated)

    print("\n============================================================")
    print(f"  Spyro 3 QA Complete in {total_sec:.1f}s")
    print(f"  Levels: {len(evaluated)} | PASS: {n_pass} | WARN: {n_warn} | FAIL: {n_fail} | Issues: {total_bugs}")
    print(f"  HTML Report : {report_dir / 'report.html'}")
    print(f"  Markdown Bug: {report_dir / 'bugs.md'}")
    print(f"  JSON Data   : {report_dir / 'results.json'}")
    print("============================================================")
    return 0 if n_fail == 0 else 2


if __name__ == "__main__":
    raise SystemExit(main())
