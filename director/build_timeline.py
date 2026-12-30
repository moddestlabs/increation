#!/usr/bin/env python3
"""
EatsFilm Director Pipeline — Timeline, Cached ElevenLabs Narration, SRT & Chapters
Generates deterministic timeline.json, YouTube captions.srt, and chapters.txt
from an episode storyboard.json.
"""

import argparse
import hashlib
import json
import os
import sys
import urllib.error
import urllib.request
import wave

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
CACHE_DIR = os.path.join(SCRIPT_DIR, ".cache")
ENV_PATH = os.path.join(SCRIPT_DIR, ".env")

DEFAULT_MODEL = "eleven_multilingual_v2"
SAMPLE_RATE = 44100


def load_dotenv(path: str) -> dict[str, str]:
    env: dict[str, str] = {}
    if not os.path.exists(path):
        return env
    with open(path, "r", encoding="utf-8") as f:
        for raw in f:
            line = raw.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            env[k.strip()] = v.strip().strip('"').strip("'")
    return env


def make_silent_wav(wav_path: str, duration_sec: float, sample_rate: int = SAMPLE_RATE) -> None:
    os.makedirs(os.path.dirname(wav_path), exist_ok=True)
    frames = max(1, int(round(duration_sec * sample_rate)))
    with wave.open(wav_path, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        wf.writeframes(b"\x00\x00" * frames)


def get_audio_duration(path: str) -> float:
    if path.lower().endswith(".wav"):
        with wave.open(path, "rb") as wf:
            return wf.getnframes() / float(wf.getframerate()) if wf.getframerate() > 0 else 0.0
    with open(path, "rb") as f:
        data = f.read()
    pos = 0
    if data[:3] == b"ID3" and len(data) >= 10:
        tag_size = ((data[6] & 0x7F) << 21) | ((data[7] & 0x7F) << 14) | ((data[8] & 0x7F) << 7) | (data[9] & 0x7F)
        pos = 10 + tag_size
    bitrates = [0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0]
    rates = [44100, 48000, 32000, 0]
    total = 0.0
    while pos + 4 <= len(data):
        if data[pos] == 0xFF and (data[pos + 1] & 0xE0) == 0xE0:
            ver = (data[pos + 1] >> 3) & 0x03
            layer = (data[pos + 1] >> 1) & 0x03
            br_idx = (data[pos + 2] >> 4) & 0x0F
            sr_idx = (data[pos + 2] >> 2) & 0x03
            pad = (data[pos + 2] >> 1) & 0x01
            if ver == 3 and layer == 1 and 0 < br_idx < 15 and sr_idx < 3:
                frame_len = (144 * bitrates[br_idx] * 1000) // rates[sr_idx] + pad
                if frame_len > 0:
                    total += 1152.0 / float(rates[sr_idx])
                    pos += frame_len
                    continue
        pos += 1
    return total if total > 0.0 else (len(data) / 16000.0)


def synthesize_elevenlabs(text: str, voice_id: str, model_id: str, api_key: str, out_mp3: str) -> None:
    url = f"https://api.elevenlabs.io/v1/text-to-speech/{voice_id}?output_format=mp3_{SAMPLE_RATE}_128"
    payload = json.dumps({
        "text": text,
        "model_id": model_id,
        "voice_settings": {
            "stability": 0.48,
            "similarity_boost": 0.78,
            "style": 0.30,
            "use_speaker_boost": True,
        },
    }).encode("utf-8")

    req = urllib.request.Request(
        url,
        data=payload,
        method="POST",
        headers={
            "xi-api-key": api_key,
            "Content-Type": "application/json",
            "Accept": "audio/mpeg",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            mp3_bytes = resp.read()
        os.makedirs(os.path.dirname(out_mp3), exist_ok=True)
        with open(out_mp3, "wb") as f:
            f.write(mp3_bytes)
    except urllib.error.HTTPError as e:
        body = e.read().decode("utf-8", errors="replace")
        raise RuntimeError(f"ElevenLabs API error {e.code}: {body}") from e


def format_srt_time(seconds: float) -> str:
    ms_total = max(0, int(round(seconds * 1000.0)))
    hrs = ms_total // 3600000
    mins = (ms_total % 3600000) // 60000
    secs = (ms_total % 60000) // 1000
    ms = ms_total % 1000
    return f"{hrs:02d}:{mins:02d}:{secs:02d},{ms:03d}"


def format_chapter_time(seconds: float) -> str:
    total = max(0, int(seconds))
    hrs = total // 3600
    mins = (total % 3600) // 60
    secs = total % 60
    return f"{hrs}:{mins:02d}:{secs:02d}" if hrs > 0 else f"{mins}:{secs:02d}"


def main() -> int:
    parser = argparse.ArgumentParser(description="Build EatsFilm deterministic timeline from storyboard.json")
    parser.add_argument("storyboard", help="Path to episode storyboard.json")
    parser.add_argument("--dry-run", action="store_true", help="Use silent placeholder WAVs (no ElevenLabs spend)")
    parser.add_argument("--voice-id", default="", help="Override ElevenLabs voice_id")
    args = parser.parse_args()

    sb_path = os.path.abspath(args.storyboard)
    episode_dir = os.path.dirname(sb_path)
    out_dir = os.path.join(episode_dir, "out")
    os.makedirs(out_dir, exist_ok=True)
    os.makedirs(CACHE_DIR, exist_ok=True)

    with open(sb_path, "r", encoding="utf-8") as f:
        sb = json.load(f)

    env = load_dotenv(ENV_PATH)
    api_key = os.environ.get("ELEVENLABS_API_KEY") or env.get("ELEVENLABS_API_KEY", "")
    voice_id = args.voice_id or sb.get("voice_id") or env.get("ELEVENLABS_VOICE_ID", "")
    model_id = sb.get("model_id", DEFAULT_MODEL)
    slug = sb.get("slug", os.path.basename(episode_dir))

    if not args.dry_run and (not api_key or not voice_id):
        print("Error: ELEVENLABS_API_KEY and voice_id are required (or pass --dry-run).", file=sys.stderr)
        return 1

    resolved_beats = []
    srt_lines = []
    chapters = []
    cursor_sec = float(sb.get("intro_pad_sec", 0.5))

    for idx, beat in enumerate(sb.get("beats", [])):
        narration = beat.get("narration", "").strip()
        pad_sec = float(beat.get("pad_sec", 0.75))
        chapter = beat.get("chapter", "").strip()
        audio_path = ""
        speech_sec = float(beat.get("duration_sec", 0.0))

        if narration:
            key_src = f"{voice_id}|{model_id}|{narration}".encode("utf-8")
            h = hashlib.sha256(key_src).hexdigest()[:20]
            if args.dry_run:
                words = max(1, len(narration.split()))
                speech_sec = max(1.5, words / 2.6)
                audio_path = os.path.join(out_dir, f"_dry_{idx:02d}.wav")
                make_silent_wav(audio_path, speech_sec)
            else:
                cached_mp3 = os.path.join(CACHE_DIR, f"{slug}_{idx:02d}_el_{h}.mp3")
                if not os.path.exists(cached_mp3):
                    print(f"[TTS] Synthesizing beat {idx:02d}...")
                    synthesize_elevenlabs(narration, voice_id, model_id, api_key, cached_mp3)
                else:
                    print(f"[TTS] Cache hit beat {idx:02d}")
                audio_path = cached_mp3
                speech_sec = get_audio_duration(cached_mp3)

        if chapter:
            chapters.append(f"{format_chapter_time(cursor_sec)} {chapter}")

        if narration:
            srt_idx = len(srt_lines) + 1
            srt_lines.append(
                f"{srt_idx}\n{format_srt_time(cursor_sec)} --> {format_srt_time(cursor_sec + speech_sec)}\n"
                f"{beat.get('subtitle', narration)}\n"
            )

        out_beat = dict(beat)
        out_beat["id"] = beat.get("id", f"beat_{idx:02d}")
        out_beat["start_sec"] = round(cursor_sec, 4)
        out_beat["speech_sec"] = round(speech_sec, 4)
        out_beat["pad_sec"] = round(pad_sec, 4)
        out_beat["audio_path"] = audio_path
        resolved_beats.append(out_beat)

        cursor_sec += speech_sec + pad_sec

    timeline = {
        "slug": slug,
        "title": sb.get("title", slug),
        "style": sb.get("style", "map-explainer"),
        "duration_sec": round(cursor_sec, 4),
        "beats": resolved_beats,
    }
    for passthrough in (
        "camera_track",
        "year_track",
        "routes",
        "labels",
        "source_line",
        "cross_section",
        "chronicle_path",
        "default_year",
        "show_year_badge",
    ):
        if passthrough in sb:
            timeline[passthrough] = sb[passthrough]

    timeline_path = os.path.join(out_dir, "timeline.json")
    with open(timeline_path, "w", encoding="utf-8") as f:
        json.dump(timeline, f, indent=2, ensure_ascii=False)

    srt_path = os.path.join(out_dir, "captions.srt")
    with open(srt_path, "w", encoding="utf-8") as f:
        f.write("\n".join(srt_lines))

    if chapters:
        chapters_path = os.path.join(out_dir, "chapters.txt")
        with open(chapters_path, "w", encoding="utf-8") as f:
            f.write("\n".join(chapters) + "\n")

    print(f"[Director] Wrote {timeline_path} ({len(resolved_beats)} beats, {cursor_sec:.2f}s)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
