#!/usr/bin/env python3
"""
EatsFilm 4K/60fps Non-Realtime Video Exporter
Drives eatsfilm.exe --export-video (deterministic WebGPU offscreen capture +
sample-accurate offline audio) and muxes the final YouTube-ready MP4 via FFmpeg
with two-pass loudnorm (-14 LUFS).
"""

import argparse
import glob
import os
import shutil
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, ".."))


def find_ffmpeg() -> str | None:
    found = shutil.which("ffmpeg")
    if found:
        return found
    local_app = os.environ.get("LOCALAPPDATA", "")
    if local_app:
        winget_link = os.path.join(local_app, "Microsoft", "WinGet", "Links", "ffmpeg.exe")
        if os.path.exists(winget_link):
            return winget_link
        for p in glob.glob(os.path.join(local_app, "Microsoft", "WinGet", "Packages", "Gyan.FFmpeg*", "*", "bin", "ffmpeg.exe")):
            if os.path.exists(p):
                return p
    return None


def detect_best_encoder(ffmpeg_bin: str) -> str:
    try:
        out = subprocess.check_output([ffmpeg_bin, "-hide_banner", "-encoders"], stderr=subprocess.STDOUT, text=True, timeout=10)
    except Exception:
        return "x264"
    for short_name, codec in [("nvenc", "h264_nvenc"), ("amf", "h264_amf"), ("qsv", "h264_qsv"), ("videotoolbox", "h264_videotoolbox")]:
        if codec not in out:
            continue
        try:
            probe = subprocess.run(
                [ffmpeg_bin, "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "color=black:s=256x256:d=0.04",
                 "-frames:v", "1", "-c:v", codec, "-f", "null", "-"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=10,
            )
            if probe.returncode == 0:
                return short_name
        except Exception:
            continue
    return "x264"


def main() -> int:
    parser = argparse.ArgumentParser(description="Export EatsFilm episode to 4K/60fps MP4")
    parser.add_argument("episode_dir", help="Path to episode directory (e.g. episodes/01_legion_decapolis)")
    parser.add_argument("--width", type=int, default=3840)
    parser.add_argument("--height", type=int, default=2160)
    parser.add_argument("--fps", type=int, default=60)
    parser.add_argument("--encoder", choices=["auto", "nvenc", "amf", "qsv", "videotoolbox", "x264"], default="auto")
    parser.add_argument("--thumb-sec", type=float, default=5.0)
    args = parser.parse_args()

    ffmpeg_bin = find_ffmpeg()
    if not ffmpeg_bin:
        print("Error: ffmpeg not found on PATH. Install via: winget install Gyan.FFmpeg", file=sys.stderr)
        return 1

    exe_path = os.path.join(REPO_ROOT, "build", "Release", "eatsfilm.exe")
    if not os.path.exists(exe_path):
        print(f"Error: {exe_path} not found. Build Release first.", file=sys.stderr)
        return 1

    ep_dir = os.path.abspath(args.episode_dir)
    out_dir = os.path.join(ep_dir, "out")
    timeline_path = os.path.join(out_dir, "timeline.json")
    if not os.path.exists(timeline_path):
        print(f"Error: {timeline_path} not found. Run director/build_timeline.py first.", file=sys.stderr)
        return 1

    raw_dir = os.path.join(out_dir, "_raw")
    os.makedirs(raw_dir, exist_ok=True)
    resolved_encoder = detect_best_encoder(ffmpeg_bin) if args.encoder == "auto" else args.encoder

    print(f"[1/3] Rendering {args.width}x{args.height} @ {args.fps}fps (encoder: {resolved_encoder})...")
    cmd_render = [
        exe_path,
        "--timeline", timeline_path,
        "--export-video", raw_dir,
        "--ffmpeg-bin", ffmpeg_bin,
        "--video-encoder", resolved_encoder,
        "--width", str(args.width),
        "--height", str(args.height),
        "--fps", str(args.fps),
    ]
    res = subprocess.run(cmd_render, cwd=REPO_ROOT)
    if res.returncode != 0:
        return res.returncode

    video_only = os.path.join(raw_dir, "video_only.mp4")
    audio_wav = os.path.join(raw_dir, "audio.wav")
    slug = os.path.basename(ep_dir)
    final_mp4 = os.path.join(out_dir, f"{slug}-{args.width}x{args.height}-{args.fps}fps.mp4")

    print("[2/3] Muxing video + -14 LUFS normalized audio...")
    mux_cmd = [
        ffmpeg_bin, "-y", "-loglevel", "warning",
        "-i", video_only,
        "-i", audio_wav,
        "-c:v", "copy",
        "-af", "loudnorm=I=-14:TP=-1:LRA=11",
        "-c:a", "aac", "-b:a", "256k",
        "-movflags", "+faststart",
        final_mp4,
    ]
    res = subprocess.run(mux_cmd)
    if res.returncode != 0:
        return res.returncode

    thumb_jpg = os.path.join(out_dir, f"{slug}-thumbnail.jpg")
    print(f"[3/3] Capturing thumbnail at {args.thumb_sec:.1f}s...")
    subprocess.run([
        ffmpeg_bin, "-y", "-loglevel", "error",
        "-ss", str(args.thumb_sec),
        "-i", final_mp4,
        "-frames:v", "1", "-vf", "scale=1280:720",
        thumb_jpg,
    ])
    print(f"[Done] {final_mp4}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
